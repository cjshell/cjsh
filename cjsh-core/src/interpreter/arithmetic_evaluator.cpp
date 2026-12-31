/*
  arithmetic_evaluator.cpp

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

#include "arithmetic_evaluator.h"

#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <functional>
#include <limits>
#include <locale>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include <vector>
#include "dialect_services.h"
#include "error_out.h"
#include "interpreter_error.h"
#include "parser_utils.h"
#include "string_utils.h"

namespace {

// Bash rejects a carriage return, a vertical tab, and a form feed in an expression.
inline bool is_ascii_space(char c) {
    return c == ' ' || c == '\t' || c == '\n';
}

inline bool is_ascii_digit(char c) {
    return static_cast<unsigned char>(c - '0') <= 9;
}

// Shell arithmetic wraps on overflow, as two's complement does. Unsigned math wraps
// without undefined behavior.
long long wrap_add(long long a, long long b) {
    return static_cast<long long>(static_cast<unsigned long long>(a) +
                                  static_cast<unsigned long long>(b));
}

long long wrap_sub(long long a, long long b) {
    return static_cast<long long>(static_cast<unsigned long long>(a) -
                                  static_cast<unsigned long long>(b));
}

long long wrap_mul(long long a, long long b) {
    return static_cast<long long>(static_cast<unsigned long long>(a) *
                                  static_cast<unsigned long long>(b));
}

// The value of a digit in base, or -1. Bases above 36 use a-z, A-Z, @, and _ in order.
int digit_value(char c, int base) {
    int value = -1;
    if (c >= '0' && c <= '9') {
        value = c - '0';
    } else if (c >= 'a' && c <= 'z') {
        value = c - 'a' + 10;
    } else if (c >= 'A' && c <= 'Z') {
        value = c - 'A' + (base <= 36 ? 10 : 36);
    } else if (c == '@' && base > 36) {
        value = 62;
    } else if (c == '_' && base > 36) {
        value = 63;
    }
    return value < base ? value : -1;
}

// Parse the unsigned part of a C integer. Stop before the first invalid digit.
struct Magnitude {
    unsigned long long value;
    size_t length;
};

Magnitude integer_magnitude(std::string_view text) {
    int base = 10;
    size_t prefix = 0;
    if (text.size() > 1 && text.front() == '0') {
        if (text[1] == 'x' || text[1] == 'X') {
            base = 16;
            prefix = 2;
        } else if (text[1] == 'b' || text[1] == 'B') {
            base = 2;
            prefix = 2;
        } else {
            base = 8;
        }
    }
    unsigned long long value = 0;
    const auto result =
        std::from_chars(text.data() + prefix, text.data() + text.size(), value, base);
    if (result.ec == std::errc::invalid_argument) {
        // A prefix without digits still starts with a valid zero.
        return {0, prefix ? 1U : 0U};
    }
    if (result.ec == std::errc::result_out_of_range) {
        value = std::numeric_limits<unsigned long long>::max();
    }
    return {value, static_cast<size_t>(result.ptr - text.data())};
}

constexpr unsigned long long kMaxInteger = std::numeric_limits<long long>::max();

constexpr size_t kArithBytecodeMaxOps = 64;
constexpr size_t kArithBytecodeMaxStack = 64;
constexpr size_t kArithCacheSize = 32;
constexpr size_t kArithCacheMaxExprLen = 512;

enum class BytecodeKind : std::uint8_t {
    PushConst,
    LoadVar,
    StoreVar,
    PreInc,
    PreDec,
    PostInc,
    PostDec,
    UnaryNeg,
    UnaryNot,
    UnaryBitNot,
    BinaryOp,
    Pop,
    LogOrBranch,
    LogAndBranch,
    ToBool,
    CondBranch,
    Jump,
};

struct BytecodeOp {
    BytecodeKind kind = BytecodeKind::PushConst;
    std::uint8_t op = 0;
    std::uint16_t arg1 = 0;
    std::uint16_t arg2 = 0;
    long long imm = 0;
};

struct CompiledArithExpr {
    std::string expr;
    std::array<BytecodeOp, kArithBytecodeMaxOps> ops{};
    std::uint8_t op_count = 0;
    std::uint32_t active = 0;
};

}  // namespace

ArithmeticEvaluator::ArithmeticEvaluator(VariableReader var_reader, VariableWriter var_writer)
    : read_variable(std::move(var_reader)), write_variable(std::move(var_writer)) {
}

ArithmeticEvaluator::ArithmeticEvaluator(void* context, FastVariableReader var_reader,
                                         FastVariableWriter var_writer,
                                         FastTargetResolver target_resolver)
    : fast_context_(context),
      fast_reader_(var_reader),
      fast_writer_(var_writer),
      fast_target_resolver_(target_resolver) {
}

long long ArithmeticEvaluator::integer_operand(std::string_view text) {
    constexpr std::string_view spaces = " \t\n\v\f\r";
    const auto first = text.find_first_not_of(spaces);
    if (first == std::string_view::npos) {
        return 0;
    }
    auto digits = text.substr(first, text.find_last_not_of(spaces) + 1 - first);
    const bool negative = digits.front() == '-';
    if (negative || digits.front() == '+') {
        digits.remove_prefix(1);
    }
    const auto magnitude = integer_magnitude(digits);
    if (!magnitude.length || magnitude.length != digits.size() ||
        magnitude.value > kMaxInteger + (negative ? 1ULL : 0ULL)) {
        throw ArithmeticError("Invalid integer: " + std::string(text));
    }
    if (magnitude.value > kMaxInteger) {
        return std::numeric_limits<long long>::min();
    }
    const auto value = static_cast<long long>(magnitude.value);
    return negative ? -value : value;
}

long long ArithmeticEvaluator::evaluate(std::string_view expr, FloatingPoint* floating,
                                        bool extended) {
    if (active_) {
        // A callback can evaluate another expression. Share the callbacks and isolate the parser.
        ArithmeticEvaluator nested(fast_context_, fast_reader_, fast_writer_,
                                   fast_target_resolver_);
        nested.read_variable = std::ref(read_variable);
        nested.write_variable = std::ref(write_variable);
        return nested.evaluate(expr, floating, extended);
    }
    active_ = true;
    struct EvaluationScope {
        ArithmeticEvaluator& evaluator;
        ~EvaluationScope() {
            evaluator.resolved_names_.clear();
            evaluator.active_ = false;
        }
    } scope{*this};
    floating_ = floating;
    extended_ = extended;

    text_ = expr;
    pos_ = 0;
    peek_pos_ = std::string_view::npos;
    skip_ = 0;
    skip_spaces();

    // The fast paths compile extended operators and share cached expressions.
    if (!extended_) {
        return evaluate_expression();
    }
    if (pos_ >= text_.size()) {
        return 0;
    }
    long long simple = 0;
    if (floating_) {
        if (evaluate_simple<true>(simple)) {
            return simple;
        }
    } else if (evaluate_simple<false>(simple) || evaluate_cached_bytecode(expr, simple)) {
        return simple;
    }
    return evaluate_expression();
}

long long ArithmeticEvaluator::evaluate_expression() {
    const Value result = comma(0);
    skip_spaces();
    if (pos_ < text_.size()) {
        fail("syntax error in expression");
    }
    if (floating_) {
        floating_->result = result.real;
    }
    return result.real ? static_cast<long long>(result.truth()) : result.number;
}

template <bool floating>
bool ArithmeticEvaluator::evaluate_simple(long long& result) {
    struct Operand {
        std::string_view name;
        long long number = 0;
    };
    const char* const data = text_.data();
    const size_t size = text_.size();
    size_t at = pos_;
    const auto spaces = [&] {
        while (at < size && is_ascii_space(data[at])) {
            ++at;
        }
    };
    // Delay variable reads until the entire expression matches.
    const auto operand = [&](Operand& out) {
        const size_t start = at;
        if (at < size && is_valid_identifier_start(data[at])) {
            ++at;
            while (at < size && is_valid_identifier_char(data[at])) {
                ++at;
            }
            if (at < size && data[at] == '[') {
                return false;
            }
            out.name = text_.substr(start, at - start);
            return true;
        }
        if (at == size || !is_ascii_digit(data[at])) {
            return false;
        }
        if (data[at] == '0' && (at + 1 == size || (!is_valid_identifier_char(data[at + 1]) &&
                                                   data[at + 1] != '#' && data[at + 1] != '@'))) {
            out.number = 0;
            ++at;
            return true;
        }
        if (data[at] >= '1' && data[at] <= '9') {
            size_t scan = at + 1;
            long long val = data[at] - '0';
            while (scan < size && is_ascii_digit(data[scan]) && scan - at < 18) {
                val = val * 10 + (data[scan] - '0');
                ++scan;
            }
            if (scan == size ||
                (!is_valid_identifier_char(data[scan]) && data[scan] != '#' && data[scan] != '@')) {
                out.number = val;
                at = scan;
                return true;
            }
        }
        if constexpr (floating) {
            // The full parser handles long literals and the Zsh base rules.
            return false;
        }
        const auto parsed = std::from_chars(data + at, data + size, out.number);
        if (parsed.ec != std::errc{}) {
            return false;
        }
        at = static_cast<size_t>(parsed.ptr - data);
        if (data[start] == '0' && at - start > 1) {
            return false;
        }
        return at == size ||
               (!is_valid_identifier_char(data[at]) && data[at] != '#' && data[at] != '@');
    };
    const auto value = [&](const Operand& item, Op op = Op::None) {
        if constexpr (floating) {
            return item.name.empty() ? Value{item.number, {}} : read_floating(item.name, op);
        } else {
            return item.name.empty() ? item.number : read(item.name);
        }
    };
    const auto finish = [&](const auto& answer) {
        if constexpr (floating) {
            floating_->result = answer.real;
            result = answer.real ? static_cast<long long>(answer.truth()) : answer.number;
        } else {
            result = answer;
        }
        pos_ = at;
        return true;
    };
    const auto update = [&](const Operand& target, bool inc, bool prefix) {
        const auto original = value(target, inc ? Op::Inc : Op::Dec);
        if constexpr (floating) {
            const auto next = combine(inc ? Op::Add : Op::Sub, original, {1, {}});
            store(target.name, next);
            return finish(prefix ? next : original);
        } else {
            const auto next = inc ? wrap_add(original, 1) : wrap_sub(original, 1);
            write(target.name, next);
            return finish(prefix ? next : original);
        }
    };

    if (at + 2 < size &&
        ((data[at] == '+' && data[at + 1] == '+') || (data[at] == '-' && data[at + 1] == '-'))) {
        const bool inc = data[at] == '+';
        at += 2;
        spaces();
        Operand target;
        if (operand(target) && !target.name.empty()) {
            spaces();
            if (at == size) {
                return update(target, inc, true);
            }
        }
        return false;
    }

    Operand left;
    if (!operand(left)) {
        return false;
    }
    spaces();
    if (at == size) {
        return finish(value(left));
    }

    const char c = data[at];
    const char n = (at + 1 < size) ? data[at + 1] : '\0';

    // Postfix increment and decrement on a plain identifier: x++, x--.
    if (!left.name.empty() && ((c == '+' && n == '+') || (c == '-' && n == '-'))) {
        at += 2;
        spaces();
        if (at == size) {
            return update(left, c == '+', false);
        }
        return false;
    }

    Op op = Op::None;
    size_t op_len = 1;
    bool compound_assign = false;
    switch (c) {
        case '+':
            if (n == '+') {
                return false;
            }
            if (n == '=') {
                if (left.name.empty()) {
                    return false;
                }
                op = Op::AddAssign;
                op_len = 2;
                compound_assign = true;
            } else {
                op = Op::Add;
            }
            break;
        case '-':
            if (n == '-') {
                return false;
            }
            if (n == '=') {
                if (left.name.empty()) {
                    return false;
                }
                op = Op::SubAssign;
                op_len = 2;
                compound_assign = true;
            } else {
                op = Op::Sub;
            }
            break;
        case '*':
            if (n == '*') {
                return false;
            }
            if (n == '=') {
                if (left.name.empty()) {
                    return false;
                }
                op = Op::MulAssign;
                op_len = 2;
                compound_assign = true;
            } else {
                op = Op::Mul;
            }
            break;
        case '/':
            if (n == '=') {
                if (left.name.empty()) {
                    return false;
                }
                op = Op::DivAssign;
                op_len = 2;
                compound_assign = true;
            } else {
                op = Op::Div;
            }
            break;
        case '%':
            if (n == '=') {
                if (left.name.empty()) {
                    return false;
                }
                op = Op::ModAssign;
                op_len = 2;
                compound_assign = true;
            } else {
                op = Op::Mod;
            }
            break;
        case '<':
            if (n == '<') {
                return false;
            }
            if (n == '=') {
                op = Op::Le;
                op_len = 2;
            } else {
                op = Op::Lt;
            }
            break;
        case '>':
            if (n == '>') {
                return false;
            }
            if (n == '=') {
                op = Op::Ge;
                op_len = 2;
            } else {
                op = Op::Gt;
            }
            break;
        case '=':
            if (n == '=') {
                op = Op::Eq;
                op_len = 2;
            } else {
                if (left.name.empty()) {
                    return false;
                }
                op = Op::Assign;
            }
            break;
        case '!':
            if (n != '=') {
                return false;
            }
            op = Op::Ne;
            op_len = 2;
            break;
        default:
            return false;
    }

    at += op_len;
    spaces();
    Operand right;
    if (!operand(right)) {
        return false;
    }
    spaces();
    if (at != size) {
        return false;
    }

    if constexpr (floating) {
        Value answer;
        if (op == Op::Assign) {
            answer = value(right);
        } else {
            const auto lhs = value(left);
            answer = combine(op, lhs, value(right));
        }
        if (compound_assign || op == Op::Assign) {
            store(left.name, answer);
        }
        return finish(answer);
    } else {
        if (op == Op::Assign) {
            const long long rhs = value(right);
            write(left.name, rhs);
            return finish(rhs);
        }
        const long long a = value(left);
        const long long b = value(right);
        const long long computed = apply(op, a, b);
        if (compound_assign) {
            write(left.name, computed);
        }
        return finish(computed);
    }
}

void ArithmeticEvaluator::skip_spaces() {
    const char* const data = text_.data();
    const size_t size = text_.size();
    while (pos_ < size && is_ascii_space(data[pos_])) {
        ++pos_;
    }
}

ArithmeticEvaluator::OpToken ArithmeticEvaluator::scan_op(std::string_view text, size_t at,
                                                          bool extended) {
    const size_t size = text.size();
    if (at >= size) {
        return {Op::None, 0};
    }
    const char* const data = text.data();
    const char c = data[at];
    const char n = (at + 1 < size) ? data[at + 1] : '\0';
    switch (c) {
        case '<':
            if (n == '<') {
                return (at + 2 < size && data[at + 2] == '=') ? OpToken{Op::ShlAssign, 3}
                                                              : OpToken{Op::Shl, 2};
            }
            return n == '=' ? OpToken{Op::Le, 2} : OpToken{Op::Lt, 1};
        case '>':
            if (n == '>') {
                return (at + 2 < size && data[at + 2] == '=') ? OpToken{Op::ShrAssign, 3}
                                                              : OpToken{Op::Shr, 2};
            }
            return n == '=' ? OpToken{Op::Ge, 2} : OpToken{Op::Gt, 1};
        case '*':
            if (extended && n == '*') {
                return {Op::Pow, 2};
            }
            return n == '=' ? OpToken{Op::MulAssign, 2} : OpToken{Op::Mul, 1};
        case '=':
            return n == '=' ? OpToken{Op::Eq, 2} : OpToken{Op::Assign, 1};
        case '!':
            return n == '=' ? OpToken{Op::Ne, 2} : OpToken{Op::Bang, 1};
        case '&':
            if (n == '&') {
                return {Op::LogAnd, 2};
            }
            return n == '=' ? OpToken{Op::AndAssign, 2} : OpToken{Op::BitAnd, 1};
        case '|':
            if (n == '|') {
                return {Op::LogOr, 2};
            }
            return n == '=' ? OpToken{Op::OrAssign, 2} : OpToken{Op::BitOr, 1};
        case '+':
            if (extended && n == '+') {
                return {Op::Inc, 2};
            }
            return n == '=' ? OpToken{Op::AddAssign, 2} : OpToken{Op::Add, 1};
        case '-':
            if (extended && n == '-') {
                return {Op::Dec, 2};
            }
            return n == '=' ? OpToken{Op::SubAssign, 2} : OpToken{Op::Sub, 1};
        case '/':
            return n == '=' ? OpToken{Op::DivAssign, 2} : OpToken{Op::Div, 1};
        case '%':
            return n == '=' ? OpToken{Op::ModAssign, 2} : OpToken{Op::Mod, 1};
        case '^':
            return n == '=' ? OpToken{Op::XorAssign, 2} : OpToken{Op::BitXor, 1};
        case '~':
            return {Op::Tilde, 1};
        case '?':
            return {Op::Question, 1};
        case ':':
            return {Op::Colon, 1};
        case ',':
            return {Op::Comma, 1};
        case '(':
            return {Op::LParen, 1};
        case ')':
            return {Op::RParen, 1};
        default:
            return {Op::None, 0};
    }
}

ArithmeticEvaluator::OpToken ArithmeticEvaluator::peek_op() {
    if (peek_pos_ == pos_) {
        pos_ = peek_after_spaces_;
        return peek_tok_;
    }
    skip_spaces();
    const size_t after_spaces = pos_;
    OpToken token = scan_op(text_, after_spaces, extended_);
    peek_pos_ = after_spaces;
    peek_after_spaces_ = after_spaces;
    peek_tok_ = token;
    return token;
}

bool ArithmeticEvaluator::accept(Op op) {
    const OpToken tok = peek_op();
    if (tok.op != op) {
        return false;
    }
    pos_ += tok.len;
    return true;
}

void ArithmeticEvaluator::fail(const std::string& message) const {
    const std::string_view token = pos_ < text_.size() ? text_.substr(pos_) : std::string_view();
    throw ArithmeticError(message + " (error token is \"" + std::string(token) + "\")");
}

long long ArithmeticEvaluator::read(std::string_view name) {
    if (skip_ > 0) {
        return 0;
    }
    if (fast_reader_ != nullptr) {
        return fast_reader_(fast_context_, name);
    }
    return read_variable(std::string(name));
}

void ArithmeticEvaluator::write(std::string_view name, long long value) {
    if (skip_ > 0) {
        return;
    }
    if (fast_writer_ != nullptr) {
        fast_writer_(fast_context_, name, value);
        return;
    }
    write_variable(std::string(name), value);
}

long long ArithmeticEvaluator::apply(Op op, long long a, long long b) {
    switch (op) {
        case Op::Add:
        case Op::AddAssign:
            return wrap_add(a, b);
        case Op::Sub:
        case Op::SubAssign:
            return wrap_sub(a, b);
        case Op::Mul:
        case Op::MulAssign:
            return wrap_mul(a, b);
        case Op::Div:
        case Op::DivAssign:
        case Op::Mod:
        case Op::ModAssign: {
            if (b == 0) {
                if (skip_ > 0) {
                    return 0;
                }
                throw ArithmeticError("Division by zero");
            }
            const bool is_div = (op == Op::Div || op == Op::DivAssign);
            // LLONG_MIN / -1 overflows. Wrap it as bash does.
            if (b == -1) {
                return is_div ? wrap_sub(0, a) : 0;
            }
            return is_div ? a / b : a % b;
        }
        case Op::Eq:
            return a == b ? 1 : 0;
        case Op::Ne:
            return a != b ? 1 : 0;
        case Op::Lt:
            return a < b ? 1 : 0;
        case Op::Gt:
            return a > b ? 1 : 0;
        case Op::Le:
            return a <= b ? 1 : 0;
        case Op::Ge:
            return a >= b ? 1 : 0;
        case Op::Shl:
        case Op::ShlAssign:
            return static_cast<long long>(static_cast<unsigned long long>(a) << (b & 63));
        case Op::Shr:
        case Op::ShrAssign:
            return a >> (b & 63);
        case Op::BitAnd:
        case Op::AndAssign:
            return a & b;
        case Op::BitOr:
        case Op::OrAssign:
            return a | b;
        case Op::BitXor:
        case Op::XorAssign:
            return a ^ b;
        case Op::Pow: {
            if (b < 0) {
                if (skip_ > 0) {
                    return 0;
                }
                fail("exponent less than 0");
            }
            long long result = 1;
            long long base = a;
            for (unsigned long long exponent = static_cast<unsigned long long>(b); exponent != 0;
                 exponent >>= 1U) {
                if ((exponent & 1U) != 0) {
                    result = wrap_mul(result, base);
                }
                base = wrap_mul(base, base);
            }
            return result;
        }
        default:
            return 0;
    }
}

long long ArithmeticEvaluator::integer(double value) {
    if (!std::isfinite(value) || value < -0x1p63 || value >= 0x1p63) {
        throw ArithmeticError("number outside the integer range");
    }
    return static_cast<long long>(value);
}

ArithmeticEvaluator::Value ArithmeticEvaluator::combine(Op op, const Value& a, const Value& b) {
    if (!a.real && !b.real) {
        if (floating_ && op == Op::Pow && b.number < 0) {
            return {0, {}, std::pow(static_cast<double>(a.number), static_cast<double>(b.number))};
        }
        return {apply(op, a.number, b.number), {}};
    }
    if (skip_ > 0) {
        return {};
    }
    const double x = a.real.value_or(static_cast<double>(a.number));
    const double y = b.real.value_or(static_cast<double>(b.number));
    switch (op) {
        case Op::Add:
        case Op::AddAssign:
            return {0, {}, x + y};
        case Op::Sub:
        case Op::SubAssign:
            return {0, {}, x - y};
        case Op::Mul:
        case Op::MulAssign:
            return {0, {}, x * y};
        case Op::Div:
        case Op::DivAssign:
            return {0, {}, x / y};
        case Op::Mod:
        case Op::ModAssign:
            return {0, {}, std::fmod(x, y)};
            return {apply(op, integer(x), integer(y)), {}};
        case Op::Pow:
            return {0, {}, std::pow(x, y)};
        case Op::Eq:
            return {x == y, {}};
        case Op::Ne:
            return {x != y, {}};
        case Op::Gt:
            return {x > y, {}};
        case Op::Lt:
            return {x < y, {}};
        case Op::Ge:
            return {x >= y, {}};
        case Op::Le:
            return {x <= y, {}};
        default:
            return {apply(op, integer(x), integer(y)), {}};
            fail("operator requires integer operands");
    }
}

void ArithmeticEvaluator::store(std::string_view name, const Value& value) {
    if (!value.real) {
        write(name, value.number);
    } else if (skip_ == 0) {
        floating_->write(name, *value.real);
    }
}

ArithmeticEvaluator::Value ArithmeticEvaluator::comma(unsigned depth) {
    Value value = assignment(depth);
    while (extended_ && accept(Op::Comma)) {
        value = assignment(depth);
        value.name = {};
    }
    return value;
}

ArithmeticEvaluator::Value ArithmeticEvaluator::assignment(unsigned depth) {
    Value target = conditional(depth);
    const OpToken tok = peek_op();
    if (tok.op < Op::Assign || tok.op > Op::OrAssign) {
        return target;
    }
    if (target.name.empty()) {
        if (!extended_) {
            return target;
        }
        fail("attempted assignment to non-variable");
    }
    pos_ += tok.len;
    Value result = assignment(depth + 1);
    if (tok.op != Op::Assign) {
        // In the integer grammar the right operand can change the target before the read.
        if (!extended_) {
            target.number = read(target.name);
        }
        result = combine(tok.op, target, result);
    }
    store(target.name, result);
    result.name = floating_ ? target.name : std::string_view{};
    return result;
}

ArithmeticEvaluator::Value ArithmeticEvaluator::conditional(unsigned depth) {
    Value condition = binary(depth, 4);
    if (!accept(Op::Question)) {
        return condition;
    }
    const bool take_first = condition.truth();
    skip_ += take_first ? 0 : 1;
    Value first = floating_ ? conditional(depth + 1) : comma(depth + 1);
    skip_ -= take_first ? 0 : 1;
    if (!accept(Op::Colon)) {
        fail("`:' expected for conditional expression");
    }
    skip_ += take_first ? 1 : 0;
    Value second = conditional(depth + 1);
    skip_ -= take_first ? 1 : 0;
    Value result = take_first ? first : second;
    result.name = {};
    return result;
}

int ArithmeticEvaluator::OpToken::precedence() const {
    static constexpr auto kBinaryPrec = [] {
        std::array<std::uint8_t, static_cast<size_t>(Op::Tilde) + 1> prec{};
        prec[static_cast<size_t>(Op::LogOr)] = 4;
        prec[static_cast<size_t>(Op::LogAnd)] = 5;
        prec[static_cast<size_t>(Op::BitOr)] = 6;
        prec[static_cast<size_t>(Op::BitXor)] = 7;
        prec[static_cast<size_t>(Op::BitAnd)] = 8;
        prec[static_cast<size_t>(Op::Eq)] = 9;
        prec[static_cast<size_t>(Op::Ne)] = 9;
        prec[static_cast<size_t>(Op::Lt)] = 10;
        prec[static_cast<size_t>(Op::Gt)] = 10;
        prec[static_cast<size_t>(Op::Le)] = 10;
        prec[static_cast<size_t>(Op::Ge)] = 10;
        prec[static_cast<size_t>(Op::Shl)] = 11;
        prec[static_cast<size_t>(Op::Shr)] = 11;
        prec[static_cast<size_t>(Op::Add)] = 12;
        prec[static_cast<size_t>(Op::Sub)] = 12;
        prec[static_cast<size_t>(Op::Mul)] = 13;
        prec[static_cast<size_t>(Op::Div)] = 13;
        prec[static_cast<size_t>(Op::Mod)] = 13;
        prec[static_cast<size_t>(Op::Pow)] = 14;
        return prec;
    }();
    return kBinaryPrec[static_cast<size_t>(op)];
}

ArithmeticEvaluator::Value ArithmeticEvaluator::binary(unsigned depth, int min_prec) {
    Value left = unary(depth);
    for (;;) {
        OpToken tok = peek_op();
        // postfix(depth) takes ++ and -- after a variable. After another operand, Bash
        // reads a binary sign and a unary sign, so 7--3 is 10. bash does not do this before
        // a variable.
        if (!floating_ && (tok.op == Op::Inc || tok.op == Op::Dec)) {
            size_t next = pos_ + tok.len;
            while (next < text_.size() && is_ascii_space(text_[next])) {
                ++next;
            }
            if (next == text_.size() || !is_valid_identifier_start(text_[next])) {
                tok = {tok.op == Op::Inc ? Op::Add : Op::Sub, 1};
            }
        }
        const int prec = tok.precedence();
        if (prec < min_prec) {
            // Report an invalid character before an enclosing assignment writes a value.
            if (extended_ && tok.op == Op::None && pos_ < text_.size() &&
                !is_valid_identifier_char(text_[pos_])) {
                fail("syntax error: invalid arithmetic operator");
            }
            return left;
        }
        pos_ += tok.len;
        if (tok.op == Op::LogOr) {
            const bool known = left.truth();
            skip_ += known ? 1 : 0;
            const bool right = binary(depth + 1, 5).truth();
            skip_ -= known ? 1 : 0;
            left = {(known || right) ? 1 : 0, {}};
        } else if (tok.op == Op::LogAnd) {
            const bool known = !left.truth();
            skip_ += known ? 1 : 0;
            const bool right = binary(depth + 1, 6).truth();
            skip_ -= known ? 1 : 0;
            left = {(!known && right) ? 1 : 0, {}};
        } else {
            // ** groups from the right: 2**3**2 is 2**9.
            const int next_prec = tok.op == Op::Pow ? prec : prec + 1;
            left = combine(tok.op, left, binary(depth + 1, next_prec));
        }
    }
}

ArithmeticEvaluator::Value ArithmeticEvaluator::unary(unsigned depth) {
    if (depth > 128) {
        throw ArithmeticError("arithmetic expression exceeds the nesting limit");
    }
    const OpToken tok = peek_op();
    if (tok.op == Op::Inc || tok.op == Op::Dec) {
        pos_ += tok.len;
        skip_spaces();
        // ++ and -- before a variable change it. Before anything else, bash reads
        // them as two signs, so ++5 is 5.
        if (floating_ || (pos_ < text_.size() && is_valid_identifier_start(text_[pos_]))) {
            const Value target = primary(depth, tok.op);
            if (target.name.empty()) {
                fail("attempted assignment to non-variable");
            }

            const Value result = combine(tok.op == Op::Inc ? Op::Add : Op::Sub, target, {1, {}});
            store(target.name, result);
            return result;
        }
        Value value = unary(depth + 1);
        value.name = {};
        return value;
    }
    if (tok.op == Op::Sub || tok.op == Op::Add || tok.op == Op::Bang || tok.op == Op::Tilde) {
        pos_ += tok.len;
        Value operand = unary(depth + 1);
        operand.name = {};
        if (tok.op == Op::Sub) {
            return combine(Op::Sub, {}, operand);
        }
        if (tok.op == Op::Bang) {
            return {!operand.truth(), {}};
        }
        if (tok.op == Op::Tilde) {
            if (operand.real) {
                return {~integer(*operand.real), {}};
                fail("operator requires an integer operand");
            }
            return {~operand.number, {}};
        }
        return operand;
    }
    return postfix(depth);
}

ArithmeticEvaluator::Value ArithmeticEvaluator::postfix(unsigned depth) {
    Value value = primary(depth);
    if (value.name.empty()) {
        return value;
    }
    const OpToken tok = peek_op();
    if (tok.op == Op::Inc || tok.op == Op::Dec) {
        pos_ += tok.len;

        store(value.name, combine(tok.op == Op::Inc ? Op::Add : Op::Sub, value, {1, {}}));
        value.name = {};
    }
    return value;
}

ArithmeticEvaluator::Value ArithmeticEvaluator::primary(unsigned depth, Op prefix) {
    skip_spaces();
    if (pos_ >= text_.size()) {
        fail("syntax error: operand expected");
    }
    const char c = text_[pos_];
    if (c == '(') {
        ++pos_;
        Value value = comma(depth + 1);
        if (!accept(Op::RParen)) {
            fail("missing `)'");
        }
        if (!floating_) {
            value.name = {};
        }
        return value;
    }
    if (floating_ && (c == '.' || is_ascii_digit(c))) {
        size_t end = pos_;
        while (end < text_.size() && is_ascii_digit(text_[end])) {
            ++end;
        }
        if (end < text_.size() && (text_[end] == '.' || text_[end] == 'e' || text_[end] == 'E')) {
            if (text_[end] == '.') {
                ++end;
                while (end < text_.size() && is_ascii_digit(text_[end])) {
                    ++end;
                }
            }
            if (end < text_.size() && (text_[end] == 'e' || text_[end] == 'E')) {
                ++end;
                if (end < text_.size() && (text_[end] == '+' || text_[end] == '-')) {
                    ++end;
                }
                while (end < text_.size() && is_ascii_digit(text_[end])) {
                    ++end;
                }
            }
            std::istringstream input{std::string(text_.substr(pos_, end - pos_))};
            input.imbue(std::locale::classic());
            double value = 0;
            if (!(input >> value) || !input.eof()) {
                fail("invalid floating-point number");
            }
            pos_ = end;
            return {0, {}, value};
        }
    }
    if (is_ascii_digit(c)) {
        return {number_literal(), {}};
    }

    if (!is_valid_identifier_start(c)) {
        fail("syntax error: operand expected");
    }
    const size_t start = pos_;
    ++pos_;
    while (pos_ < text_.size() && is_valid_identifier_char(text_[pos_])) {
        ++pos_;
    }
    if (floating_ && pos_ < text_.size() && text_[pos_] == '(') {
        const auto name = text_.substr(start, pos_ - start);
        ++pos_;
        return call_function(depth, name);
    }
    // a[expr] names an element. Resolve non-associative subscripts once so compound
    // assignments and increments do not re-evaluate subscript side effects.
    bool has_subscript = false;
    if (extended_ && pos_ < text_.size() && text_[pos_] == '[') {
        int depth = 0;
        size_t close = pos_;
        for (; close < text_.size(); ++close) {
            depth += text_[close] == '[' ? 1 : (text_[close] == ']' ? -1 : 0);
            if (depth == 0) {
                break;
            }
        }
        if (close >= text_.size()) {
            fail("missing `]'");
        }
        pos_ = close + 1;
        has_subscript = true;
    }
    std::string_view name = text_.substr(start, pos_ - start);
    if (has_subscript && skip_ == 0 && fast_target_resolver_ != nullptr) {
        std::string resolved = fast_target_resolver_(fast_context_, name);
        if (!resolved.empty() && resolved != name) {
            resolved_names_.push_front(std::move(resolved));
            name = resolved_names_.front();
        }
    }
    // A plain assignment does not read the previous value.
    if (floating_ && skip_ == 0 && peek_op().op != Op::Assign) {
        return read_floating(name, prefix == Op::None ? peek_op().op : prefix);
    }
    const auto op = peek_op().op;
    const bool defer_read =
        op == Op::Assign || (!extended_ && op >= Op::MulAssign && op <= Op::OrAssign);
    const long long value = defer_read ? 0 : read(name);
    return {value, name};
}

ArithmeticEvaluator::Value ArithmeticEvaluator::read_floating(std::string_view name, Op op) {
    Value value{0, name};
    try {
        value.number = floating_->read(name, value.real);
    } catch (const InterpreterError& error) {
        // Zsh updates the operand even when nounset stops the expression.
        if (error.kind == InterpreterError::Kind::Nounset && (op == Op::Inc || op == Op::Dec)) {
            write(name, op == Op::Inc ? 1 : -1);
        }
        throw;
    }
    return value;
}

ArithmeticEvaluator::Value ArithmeticEvaluator::call_function(unsigned depth,
                                                              std::string_view name) {
    auto* modules = floating_->modules;
    std::vector<Value> args;
    std::string argument;
    if (modules && modules->takes_parameter_name(name)) {
        const auto close = text_.find(')', pos_);
        if (close == std::string_view::npos) {
            fail("missing ')'");
        }
        argument =
            string_utils::trim_ascii_whitespace_copy(std::string(text_.substr(pos_, close - pos_)));
        pos_ = close + 1;
    } else {
        while (!accept(Op::RParen)) {
            args.push_back(assignment(depth + 1));
            if (accept(Op::RParen)) {
                break;
            }
            if (!accept(Op::Comma)) {
                fail("expected ',' or ')'");
            }
        }
    }
    if (skip_ != 0) {
        return {};
    }
    if (!modules) {
        throw ArithmeticError("unknown function: " + std::string(name));
    }
    return modules->call_function(name, args, std::move(argument), floating_->variables);
}

std::optional<unsigned long long> ArithmeticEvaluator::zsh_literal(std::string_view digits,
                                                                   int base, bool unsigned_value) {
    if (digits.empty()) {
        return std::nullopt;
    }
    unsigned long long value = 0;
    const auto radix = static_cast<unsigned long long>(base);
    size_t used = 0;
    bool overflow = false;
    for (const char ch : digits) {
        const int digit = digit_value(ch, base);
        if (digit < 0) {
            return std::nullopt;
        }
        const auto n = static_cast<unsigned long long>(digit);
        if (overflow || value > (std::numeric_limits<unsigned long long>::max() - n) / radix) {
            overflow = true;
            continue;
        }
        value = value * radix + n;
        ++used;
    }
    if (!unsigned_value && !overflow &&
        value > static_cast<unsigned long long>(std::numeric_limits<long long>::max())) {
        value /= radix;
        --used;
    }
    if (used < digits.size()) {
        print_error(
            {ErrorType::INVALID_ARGUMENT,
             ErrorSeverity::WARNING,
             "",
             "number truncated after " + std::to_string(used) + " digits: " + std::string(digits),
             {}});
    }
    return value;
}

long long ArithmeticEvaluator::number_literal() {
    if (!extended_) {
        const auto literal = integer_magnitude(text_.substr(pos_));
        pos_ += literal.length;
        return literal.value > kMaxInteger ? std::numeric_limits<long long>::max()
                                           : static_cast<long long>(literal.value);
    }
    const size_t start = pos_;
    const char* const data = text_.data();
    const size_t size = text_.size();
    bool plain_decimal = floating_ || data[start] != '0';
    unsigned long long decimal_value = 0;
    while (pos_ < size) {
        const char ch = data[pos_];
        if (is_ascii_digit(ch)) {
            if (plain_decimal) {
                decimal_value = decimal_value * 10ULL + static_cast<unsigned long long>(ch - '0');
            }
            ++pos_;
            continue;
        }
        if (is_valid_identifier_char(ch) || ch == '#' || ch == '@') {
            plain_decimal = false;
            ++pos_;
            continue;
        }
        break;
    }
    const bool zsh = floating_;
    if (plain_decimal && (!zsh || pos_ - start < 19)) {
        return static_cast<long long>(decimal_value);
    }
    const std::string_view literal = text_.substr(start, pos_ - start);
    if (literal.size() == 1 && literal[0] == '0') {
        return 0;
    }
    int base = 10;
    std::string_view digits = literal;
    if (const size_t hash = literal.find('#'); hash != std::string_view::npos) {
        if (literal.front() == '0') {
            pos_ = start;
            fail("invalid number");
        }
        base = 0;
        for (const char d : literal.substr(0, hash)) {
            base = (is_ascii_digit(d) && base <= 64) ? base * 10 + (d - '0') : 65;
        }
        if (base < 2 || base > (floating_ ? 36 : 64)) {
            pos_ = start;
            fail("invalid arithmetic base");
        }
        digits = literal.substr(hash + 1);
    } else if (literal.size() > 1 && literal[0] == '0' &&
               (literal[1] == 'x' || literal[1] == 'X')) {
        base = 16;
        digits = literal.substr(2);
    } else if (zsh && literal.size() > 1 && literal[0] == '0' &&
               (literal[1] == 'b' || literal[1] == 'B')) {
        base = 2;
        digits = literal.substr(2);
    } else if (!floating_ && literal.size() > 1 && literal[0] == '0') {
        base = 8;
        digits = literal.substr(1);
    }
    if (literal.back() == '#') {
        pos_ = start;
        fail("invalid integer constant");
    }
    if (zsh) {
        if (const auto number = zsh_literal(digits, base, false)) {
            if (digits.data() != literal.data()) {
                floating_->literal_base = base;
            }
            return static_cast<long long>(*number);
        }
        pos_ = start;
        fail("value too great for base");
    }
    unsigned long long value = 0;
    for (const char d : digits) {
        const int digit = digit_value(d, base);
        if (digit < 0) {
            pos_ = start;
            fail("value too great for base");
        }
        value =
            value * static_cast<unsigned long long>(base) + static_cast<unsigned long long>(digit);
    }
    return static_cast<long long>(value);
}

bool ArithmeticEvaluator::evaluate_cached_bytecode(std::string_view expr, long long& result) {
    if (expr.size() > kArithCacheMaxExprLen || expr.find('[') != std::string_view::npos) {
        return false;
    }

    auto execute = [&](const CompiledArithExpr& program) -> long long {
        long long stack[kArithBytecodeMaxStack];
        stack[0] = 0;
        size_t sp = 0;
        const std::string_view src = program.expr;
        const size_t count = program.op_count;
        for (size_t pc = 0; pc < count;) {
            const BytecodeOp& ins = program.ops[pc++];
            switch (ins.kind) {
                case BytecodeKind::PushConst:
                    stack[sp++] = ins.imm;
                    break;
                case BytecodeKind::LoadVar:
                    stack[sp++] = read(src.substr(ins.arg1, ins.arg2));
                    break;
                case BytecodeKind::StoreVar:
                    write(src.substr(ins.arg1, ins.arg2), stack[sp - 1]);
                    break;
                case BytecodeKind::PreInc: {
                    const std::string_view name = src.substr(ins.arg1, ins.arg2);
                    const long long updated = wrap_add(read(name), 1);
                    write(name, updated);
                    stack[sp++] = updated;
                    break;
                }
                case BytecodeKind::PreDec: {
                    const std::string_view name = src.substr(ins.arg1, ins.arg2);
                    const long long updated = wrap_sub(read(name), 1);
                    write(name, updated);
                    stack[sp++] = updated;
                    break;
                }
                case BytecodeKind::PostInc: {
                    const std::string_view name = src.substr(ins.arg1, ins.arg2);
                    const long long original = read(name);
                    write(name, wrap_add(original, 1));
                    stack[sp++] = original;
                    break;
                }
                case BytecodeKind::PostDec: {
                    const std::string_view name = src.substr(ins.arg1, ins.arg2);
                    const long long original = read(name);
                    write(name, wrap_sub(original, 1));
                    stack[sp++] = original;
                    break;
                }
                case BytecodeKind::UnaryNeg:
                    stack[sp - 1] = wrap_sub(0, stack[sp - 1]);
                    break;
                case BytecodeKind::UnaryNot:
                    stack[sp - 1] = stack[sp - 1] == 0 ? 1 : 0;
                    break;
                case BytecodeKind::UnaryBitNot:
                    stack[sp - 1] = ~stack[sp - 1];
                    break;
                case BytecodeKind::BinaryOp: {
                    const long long b = stack[--sp];
                    const long long a = stack[sp - 1];
                    const Op op = static_cast<Op>(ins.op);
                    switch (op) {
                        case Op::Add:
                        case Op::AddAssign:
                            stack[sp - 1] = wrap_add(a, b);
                            break;
                        case Op::Sub:
                        case Op::SubAssign:
                            stack[sp - 1] = wrap_sub(a, b);
                            break;
                        case Op::Mul:
                        case Op::MulAssign:
                            stack[sp - 1] = wrap_mul(a, b);
                            break;
                        case Op::Mod:
                        case Op::ModAssign:
                            if (b == 0) {
                                throw ArithmeticError("Division by zero");
                            }
                            stack[sp - 1] = (b == -1) ? 0 : (a % b);
                            break;
                        case Op::Div:
                        case Op::DivAssign:
                            if (b == 0) {
                                throw ArithmeticError("Division by zero");
                            }
                            stack[sp - 1] = (b == -1) ? wrap_sub(0, a) : (a / b);
                            break;
                        case Op::Eq:
                            stack[sp - 1] = a == b ? 1 : 0;
                            break;
                        case Op::Ne:
                            stack[sp - 1] = a != b ? 1 : 0;
                            break;
                        case Op::Lt:
                            stack[sp - 1] = a < b ? 1 : 0;
                            break;
                        case Op::Gt:
                            stack[sp - 1] = a > b ? 1 : 0;
                            break;
                        case Op::Le:
                            stack[sp - 1] = a <= b ? 1 : 0;
                            break;
                        case Op::Ge:
                            stack[sp - 1] = a >= b ? 1 : 0;
                            break;
                        case Op::BitAnd:
                        case Op::AndAssign:
                            stack[sp - 1] = a & b;
                            break;
                        case Op::BitOr:
                        case Op::OrAssign:
                            stack[sp - 1] = a | b;
                            break;
                        case Op::BitXor:
                        case Op::XorAssign:
                            stack[sp - 1] = a ^ b;
                            break;
                        case Op::Shl:
                        case Op::ShlAssign:
                            stack[sp - 1] = static_cast<long long>(
                                static_cast<unsigned long long>(a) << (b & 63));
                            break;
                        case Op::Shr:
                        case Op::ShrAssign:
                            stack[sp - 1] = a >> (b & 63);
                            break;
                        default:
                            pos_ = ins.arg1;
                            stack[sp - 1] = apply(op, a, b);
                            break;
                    }
                    break;
                }
                case BytecodeKind::Pop:
                    --sp;
                    break;
                case BytecodeKind::LogOrBranch:
                    if (stack[sp - 1] != 0) {
                        stack[sp - 1] = 1;
                        pc = ins.arg1;
                    } else {
                        --sp;
                    }
                    break;
                case BytecodeKind::LogAndBranch:
                    if (stack[sp - 1] == 0) {
                        stack[sp - 1] = 0;
                        pc = ins.arg1;
                    } else {
                        --sp;
                    }
                    break;
                case BytecodeKind::ToBool:
                    stack[sp - 1] = stack[sp - 1] != 0 ? 1 : 0;
                    break;
                case BytecodeKind::CondBranch:
                    if (stack[--sp] == 0) {
                        pc = ins.arg1;
                    }
                    break;
                case BytecodeKind::Jump:
                    pc = ins.arg1;
                    break;
            }
        }
        return stack[0];
    };

    struct CacheEntry {
        size_t recent = 0;
        std::unique_ptr<CompiledArithExpr> program;
    };
    thread_local std::array<CacheEntry, kArithCacheSize> cache;
    const size_t hash = std::hash<std::string_view>{}(expr);
    auto& entry = cache[hash & (kArithCacheSize - 1)];
    const auto run_cached = [&](CompiledArithExpr& program) {
        struct ActiveGuard {
            std::uint32_t& count;
            ~ActiveGuard() {
                --count;
            }
        } guard{++program.active};
        result = execute(program);
        return true;
    };
    if (entry.program && entry.program->expr == expr) {
        return run_cached(*entry.program);
    }
    // Expanded expressions often change on every iteration.
    if (entry.recent != hash) {
        entry.recent = hash;
        return false;
    }

    // Compile expr into bytecode without evaluating operands or throwing.
    // On any syntax error or unsupported form, return false so the direct parser runs.
    struct Compiler {
        std::string_view text;
        size_t pos = 0;
        size_t peek_pos = std::string_view::npos;
        size_t peek_after = 0;
        OpToken peek_tok{};
        CompiledArithExpr out;
        size_t stack_depth = 0;
        int nest_depth = 0;
        bool ok = true;

        struct ExprInfo {
            bool is_lvalue = false;
            std::uint16_t name_off = 0;
            std::uint16_t name_len = 0;
            std::uint8_t load_pc = 0;
        };

        void skip_spaces() {
            const char* const d = text.data();
            const size_t n = text.size();
            while (pos < n && is_ascii_space(d[pos])) {
                ++pos;
            }
        }

        OpToken peek_op() {
            if (peek_pos == pos) {
                pos = peek_after;
                return peek_tok;
            }
            skip_spaces();
            const size_t at = pos;
            OpToken tok = ArithmeticEvaluator::scan_op(text, at);
            peek_pos = at;
            peek_after = at;
            peek_tok = tok;
            return tok;
        }

        bool accept(Op op) {
            const OpToken tok = peek_op();
            if (tok.op != op) {
                return false;
            }
            pos += tok.len;
            return true;
        }

        std::uint8_t emit(BytecodeOp op, int stack_delta) {
            if (!ok || out.op_count >= kArithBytecodeMaxOps) {
                ok = false;
                return 0;
            }
            const int next_depth = static_cast<int>(stack_depth) + stack_delta;
            if (next_depth < 0 || next_depth > static_cast<int>(kArithBytecodeMaxStack)) {
                ok = false;
                return 0;
            }
            stack_depth = static_cast<size_t>(next_depth);
            const std::uint8_t pc = out.op_count++;
            out.ops[pc] = op;
            return pc;
        }

        bool parse_identifier_span(std::uint16_t& off, std::uint16_t& len) {
            const size_t start = pos;
            ++pos;
            while (pos < text.size() && is_valid_identifier_char(text[pos])) {
                ++pos;
            }
            if (pos < text.size() && text[pos] == '[') {
                int depth = 0;
                size_t close = pos;
                for (; close < text.size(); ++close) {
                    depth += text[close] == '[' ? 1 : (text[close] == ']' ? -1 : 0);
                    if (depth == 0) {
                        break;
                    }
                }
                if (close >= text.size()) {
                    ok = false;
                    return false;
                }
                pos = close + 1;
            }
            off = static_cast<std::uint16_t>(start);
            len = static_cast<std::uint16_t>(pos - start);
            return true;
        }

        bool parse_number(long long& value_out) {
            const size_t start = pos;
            const char* const d = text.data();
            const size_t n = text.size();
            bool plain_decimal = (d[start] != '0');
            unsigned long long decimal_value = 0;
            while (pos < n) {
                const char ch = d[pos];
                if (is_ascii_digit(ch)) {
                    if (plain_decimal) {
                        decimal_value =
                            decimal_value * 10ULL + static_cast<unsigned long long>(ch - '0');
                    }
                    ++pos;
                    continue;
                }
                if (is_valid_identifier_char(ch) || ch == '#' || ch == '@') {
                    plain_decimal = false;
                    ++pos;
                    continue;
                }
                break;
            }
            if (plain_decimal) {
                value_out = static_cast<long long>(decimal_value);
                return true;
            }
            const std::string_view literal = text.substr(start, pos - start);
            if (literal.size() == 1 && literal[0] == '0') {
                value_out = 0;
                return true;
            }
            int base = 10;
            std::string_view digits = literal;
            if (const size_t hash = literal.find('#'); hash != std::string_view::npos) {
                if (literal.front() == '0') {
                    ok = false;
                    return false;
                }
                base = 0;
                for (const char digit_ch : literal.substr(0, hash)) {
                    base = (is_ascii_digit(digit_ch) && base <= 64) ? base * 10 + (digit_ch - '0')
                                                                    : 65;
                }
                if (base < 2 || base > 64) {
                    ok = false;
                    return false;
                }
                digits = literal.substr(hash + 1);
            } else if (literal.size() > 1 && literal[0] == '0' &&
                       (literal[1] == 'x' || literal[1] == 'X')) {
                base = 16;
                digits = literal.substr(2);
            } else if (literal.size() > 1 && literal[0] == '0') {
                base = 8;
                digits = literal.substr(1);
            }
            if (literal.back() == '#') {
                ok = false;
                return false;
            }
            unsigned long long value = 0;
            for (const char digit_ch : digits) {
                const int digit = digit_value(digit_ch, base);
                if (digit < 0) {
                    ok = false;
                    return false;
                }
                value = value * static_cast<unsigned long long>(base) +
                        static_cast<unsigned long long>(digit);
            }
            value_out = static_cast<long long>(value);
            return true;
        }

        ExprInfo compile_primary() {
            if (!ok) {
                return {};
            }
            skip_spaces();
            if (pos >= text.size()) {
                ok = false;
                return {};
            }
            const char c = text[pos];
            if (c == '(') {
                if (++nest_depth > 32) {
                    ok = false;
                    return {};
                }
                ++pos;
                (void)compile_comma();
                if (!accept(Op::RParen)) {
                    ok = false;
                    return {};
                }
                --nest_depth;
                return {};
            }
            if (is_ascii_digit(c)) {
                long long number = 0;
                if (!parse_number(number)) {
                    return {};
                }
                BytecodeOp ins;
                ins.kind = BytecodeKind::PushConst;
                ins.imm = number;
                (void)emit(ins, 1);
                return {};
            }
            if (!is_valid_identifier_start(c)) {
                ok = false;
                return {};
            }
            std::uint16_t off = 0;
            std::uint16_t len = 0;
            if (!parse_identifier_span(off, len)) {
                return {};
            }
            BytecodeOp ins;
            ins.kind = BytecodeKind::LoadVar;
            ins.arg1 = off;
            ins.arg2 = len;
            const std::uint8_t load_pc = emit(ins, 1);
            return {true, off, len, load_pc};
        }

        ExprInfo compile_postfix() {
            ExprInfo target = compile_primary();
            if (!ok || !target.is_lvalue) {
                return target;
            }
            const OpToken tok = peek_op();
            if (tok.op == Op::Inc || tok.op == Op::Dec) {
                pos += tok.len;
                out.ops[target.load_pc].kind =
                    tok.op == Op::Inc ? BytecodeKind::PostInc : BytecodeKind::PostDec;
                return {};
            }
            return target;
        }

        ExprInfo compile_unary() {
            if (!ok) {
                return {};
            }
            const OpToken tok = peek_op();
            if (tok.op == Op::Inc || tok.op == Op::Dec) {
                pos += tok.len;
                skip_spaces();
                if (pos < text.size() && is_valid_identifier_start(text[pos])) {
                    std::uint16_t off = 0;
                    std::uint16_t len = 0;
                    if (!parse_identifier_span(off, len)) {
                        return {};
                    }
                    BytecodeOp ins;
                    ins.kind = tok.op == Op::Inc ? BytecodeKind::PreInc : BytecodeKind::PreDec;
                    ins.arg1 = off;
                    ins.arg2 = len;
                    (void)emit(ins, 1);
                    return {};
                }
                if (++nest_depth > 32) {
                    --nest_depth;
                    ok = false;
                    return {};
                }
                (void)compile_unary();
                --nest_depth;
                return {};
            }
            if (tok.op == Op::Sub || tok.op == Op::Add || tok.op == Op::Bang ||
                tok.op == Op::Tilde) {
                if (++nest_depth > 32) {
                    --nest_depth;
                    ok = false;
                    return {};
                }
                pos += tok.len;
                (void)compile_unary();
                --nest_depth;
                if (tok.op == Op::Sub) {
                    (void)emit(BytecodeOp{BytecodeKind::UnaryNeg}, 0);
                } else if (tok.op == Op::Bang) {
                    (void)emit(BytecodeOp{BytecodeKind::UnaryNot}, 0);
                } else if (tok.op == Op::Tilde) {
                    (void)emit(BytecodeOp{BytecodeKind::UnaryBitNot}, 0);
                }
                return {};
            }
            return compile_postfix();
        }

        ExprInfo compile_binary(int min_prec) {
            ExprInfo left = compile_unary();
            while (ok) {
                const OpToken tok = peek_op();
                const int prec = tok.precedence();
                if (prec < min_prec) {
                    return left;
                }
                pos += tok.len;
                left = {};
                if (tok.op == Op::LogOr || tok.op == Op::LogAnd) {
                    const BytecodeKind branch_kind = tok.op == Op::LogOr
                                                         ? BytecodeKind::LogOrBranch
                                                         : BytecodeKind::LogAndBranch;
                    const std::uint8_t branch_pc = emit(BytecodeOp{branch_kind}, -1);
                    (void)compile_binary(tok.op == Op::LogOr ? 5 : 6);
                    (void)emit(BytecodeOp{BytecodeKind::ToBool}, 0);
                    out.ops[branch_pc].arg1 = out.op_count;
                } else {
                    const int next_prec = tok.op == Op::Pow ? prec : prec + 1;
                    (void)compile_binary(next_prec);
                    BytecodeOp ins;
                    ins.kind = BytecodeKind::BinaryOp;
                    ins.op = static_cast<std::uint8_t>(tok.op);
                    // A negative exponent reports the text after its right operand.
                    ins.arg1 = static_cast<std::uint16_t>(pos);
                    (void)emit(ins, -1);
                }
            }
            return left;
        }

        ExprInfo compile_conditional() {
            ExprInfo cond = compile_binary(4);
            if (!ok || !accept(Op::Question)) {
                return cond;
            }
            const std::uint8_t branch_pc = emit(BytecodeOp{BytecodeKind::CondBranch}, -1);
            const size_t depth_before_branches = stack_depth;
            (void)compile_comma();
            if (!ok || !accept(Op::Colon)) {
                ok = false;
                return {};
            }
            const std::uint8_t jump_pc = emit(BytecodeOp{BytecodeKind::Jump}, 0);
            out.ops[branch_pc].arg1 = out.op_count;
            stack_depth = depth_before_branches;
            (void)compile_conditional();
            out.ops[jump_pc].arg1 = out.op_count;
            return {};
        }

        ExprInfo compile_assignment() {
            ExprInfo target = compile_conditional();
            if (!ok) {
                return {};
            }
            const OpToken tok = peek_op();
            if (tok.op < Op::Assign || tok.op > Op::OrAssign) {
                return target;
            }
            if (!target.is_lvalue) {
                ok = false;
                return {};
            }
            pos += tok.len;
            if (++nest_depth > 32) {
                --nest_depth;
                ok = false;
                return {};
            }
            if (tok.op == Op::Assign) {
                // Plain assignment must not read the previous value.
                out.op_count = target.load_pc;
                --stack_depth;
                (void)compile_assignment();
            } else {
                (void)compile_assignment();
                BytecodeOp bin;
                bin.kind = BytecodeKind::BinaryOp;
                bin.op = static_cast<std::uint8_t>(tok.op);
                (void)emit(bin, -1);
            }
            --nest_depth;
            BytecodeOp store;
            store.kind = BytecodeKind::StoreVar;
            store.arg1 = target.name_off;
            store.arg2 = target.name_len;
            (void)emit(store, 0);
            return {};
        }

        ExprInfo compile_comma() {
            ExprInfo info = compile_assignment();
            while (ok && accept(Op::Comma)) {
                (void)emit(BytecodeOp{BytecodeKind::Pop}, -1);
                info = compile_assignment();
            }
            return info;
        }
    };

    Compiler compiler;
    compiler.text = expr;
    compiler.pos = pos_;
    (void)compiler.compile_comma();
    compiler.skip_spaces();
    if (!compiler.ok || compiler.pos < expr.size() || compiler.out.op_count == 0 ||
        compiler.stack_depth != 1) {
        return false;
    }

    compiler.out.expr.assign(expr);
    if (entry.program && entry.program->active != 0) {
        // A variable callback can evaluate another expression in the same slot.
        result = execute(compiler.out);
        return true;
    }
    if (!entry.program) {
        entry.program = std::make_unique<CompiledArithExpr>();
    }
    *entry.program = std::move(compiler.out);
    return run_cached(*entry.program);
}
