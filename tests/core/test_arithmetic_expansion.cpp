/*
  test_arithmetic_expansion.cpp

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

#include <climits>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "arithmetic_evaluator.h"
#include "shell.h"
#include "test_support.h"

std::unique_ptr<Shell> shell;

namespace {

struct ArithmeticCase {
    const char* expression;
    long long expected;
    std::map<std::string, long long> variables;
    std::map<std::string, long long> expected_variables;
};

void test_floating_operands(test_support::Counts& counts) {
    long long integer = 0;
    double decimal = 2.5;
    size_t reads = 0;
    ArithmeticEvaluator evaluator(nullptr,
                                  [&](const std::string&, long long value) { integer = value; });
    ArithmeticEvaluator::FloatingPoint floating;
    floating.read = [&](std::string_view name, std::optional<double>& number) {
        ++reads;
        if (name == "x") {
            number = decimal;
        }
        return integer;
    };
    floating.write = [&](std::string_view, double value) { decimal = value; };
    const auto evaluate = [&](std::string_view expression) {
        const auto result = evaluator.evaluate(expression, &floating);
        return floating.result.value_or(static_cast<double>(result));
    };
    counts.check(test_support::expect(evaluate("i=2") == 2 && integer == 2 && reads == 0,
                                      "assignment skips the previous value"));
    counts.check(test_support::expect(
        evaluate("x++") == 2.5 && decimal == 3.5 && evaluate("--x") == 2.5 && decimal == 2.5,
        "increments preserve fractional values"));
    counts.check(test_support::expect(evaluate("x+=i") == 4.5 && decimal == 4.5 &&
                                          evaluate("x/i") == 2.25 && evaluate("i<x") == 1 &&
                                          !floating.result,
                                      "mixed operands preserve the result type"));
    reads = 0;
    counts.check(test_support::expect(evaluate("x+i*2") == 8.5 && reads == 2,
                                      "a longer expression reads each operand once"));
}

void test_arithmetic_cases(test_support::Counts& counts) {
    const std::vector<ArithmeticCase> cases = {
        {"1 + 2 * 3", 7, {}, {}},
        {"(1 + 2) * 3", 9, {}, {}},
        {"20 / 3 % 4", 2, {}, {}},
        {"x / 3", -6, {{"x", -20}}, {{"x", -20}}},
        {"20 % x", 2, {{"x", 3}}, {{"x", 3}}},
        {"-20 % 3", -2, {}, {}},
        {"1 << 2 + 1", 8, {}, {}},
        {"32 >> 2", 8, {}, {}},
        {"12 & 10 ^ 1 | 2", 11, {}, {}},
        {"!0 + !8", 1, {}, {}},
        {"3 < 4 && 5 != 6", 1, {}, {}},
        {"3 == 4 || 7 >= 8", 0, {}, {}},
        {"2**3**2", 512, {}, {}},
        {"010 + 0x10 + 2#11", 27, {}, {}},
        {"64#_ - 64#@", 1, {}, {}},
        {"(x=1+2,x*2)", 6, {{"x", 0}}, {{"x", 3}}},
        {"x = y = 5", 5, {{"x", 0}, {"y", 0}}, {{"x", 5}, {"y", 5}}},
        {"x *= 3 + 2", 10, {{"x", 2}}, {{"x", 10}}},
        {"x++", 1, {{"x", 1}}, {{"x", 2}}},
        {"--x", 0, {{"x", 1}}, {{"x", 0}}},
        {"0 && (x=9)", 0, {{"x", 1}}, {{"x", 1}}},
        {"1 && (x=9)", 1, {{"x", 1}}, {{"x", 9}}},
        {"1 || (x=9)", 1, {{"x", 1}}, {{"x", 1}}},
        {"0 || (x=9)", 1, {{"x", 1}}, {{"x", 9}}},
        {"1 ? (x=4) : (x=9)", 4, {{"x", 1}}, {{"x", 4}}},
        {"0 ? 1/0 : (x=9)", 9, {{"x", 1}}, {{"x", 9}}},
        {"1 || 1/0", 1, {}, {}},
        // Simple fast path and compound assignments.
        {"x += 5", 8, {{"x", 3}}, {{"x", 8}}},
        {"x -= 5", -2, {{"x", 3}}, {{"x", -2}}},
        {"x *= 4", 12, {{"x", 3}}, {{"x", 12}}},
        {"x /= 3", 6, {{"x", 20}}, {{"x", 6}}},
        {"x %= 3", 2, {{"x", 20}}, {{"x", 2}}},
        {"x <<= 2", 12, {{"x", 3}}, {{"x", 12}}},
        {"x >>= 1", 4, {{"x", 9}}, {{"x", 4}}},
        {"x &= 6", 2, {{"x", 3}}, {{"x", 2}}},
        {"x ^= 5", 6, {{"x", 3}}, {{"x", 6}}},
        {"x |= 4", 7, {{"x", 3}}, {{"x", 7}}},
        {"++x", 4, {{"x", 3}}, {{"x", 4}}},
        {"x--", 3, {{"x", 3}}, {{"x", 2}}},
        {"++5", 5, {}, {}},
        {"--5", 5, {}, {}},
        {"+-~0", 1, {}, {}},
        {"a[1] += 5", 12, {{"a[1]", 7}}, {{"a[1]", 12}}},
        {"(x += 2) + (y -= 1)", 14, {{"x", 3}, {"y", 10}}, {{"x", 5}, {"y", 9}}},
        {"(++x) + (--y)", 13, {{"x", 3}, {"y", 10}}, {{"x", 4}, {"y", 9}}},
        {"(x++) + (y--)", 13, {{"x", 3}, {"y", 10}}, {{"x", 4}, {"y", 9}}},
        {"x += (x = 5)", 7, {{"x", 2}}, {{"x", 7}}},
        {"a[0] ? (1 << 2) + (8 >> 1) + ((3 & 6) | (1 ^ 2)) + (2 ** 3) : 0",
         19,
         {{"a[0]", 1}},
         {{"a[0]", 1}}},
        {"a[0] ? 0 : (1 || (a[0] = 9)) + (0 && (a[0] = 8))", 1, {{"a[0]", 0}}, {{"a[0]", 0}}},
        {"x + a[i+1]",
         15,
         {{"x", 4}, {"i", 2}, {"a[i+1]", 11}},
         {{"x", 4}, {"i", 2}, {"a[i+1]", 11}}},
        {"0 && (1 / 0) + (x = 9)", 0, {{"x", 1}}, {{"x", 1}}},
        {"0 && (x = 1) || (y = 2)", 1, {{"x", 0}, {"y", 0}}, {{"x", 0}, {"y", 2}}},
        {"(product - first - second) % 9 || (first % 10 == 0 && second % 10 == 0)",
         0,
         {{"product", 1260}, {"first", 21}, {"second", 60}},
         {{"product", 1260}, {"first", 21}, {"second", 60}}},
        {"(product - first - second) % 9 || (first % 10 == 0 && second % 10 == 0)",
         1,
         {{"product", 1200}, {"first", 20}, {"second", 60}},
         {{"product", 1200}, {"first", 20}, {"second", 60}}},
        {"9000000000000000000 + 1", 9000000000000000001LL, {}, {}},
        {"-9223372036854775807 - 1", LLONG_MIN, {}, {}},
    };

    for (const auto& test : cases) {
        auto variables = test.variables;
        ArithmeticEvaluator evaluator(
            [&](const std::string& name) { return variables[name]; },
            [&](const std::string& name, long long value) { variables[name] = value; });
        const long long result = evaluator.evaluate(test.expression);
        // Evaluate a second time to exercise the cached bytecode path with fresh state.
        auto variables_second = test.variables;
        ArithmeticEvaluator cached_evaluator(
            [&](const std::string& name) { return variables_second[name]; },
            [&](const std::string& name, long long value) { variables_second[name] = value; });
        const long long cached_result = cached_evaluator.evaluate(test.expression);
        const bool passed = result == test.expected && variables == test.expected_variables &&
                            cached_result == test.expected &&
                            variables_second == test.expected_variables;
        (void)counts.check(passed);
        if (!passed) {
            (void)std::fprintf(stderr, "[FAIL] arithmetic %s: result=%lld cached=%lld\n",
                               test.expression, result, cached_result);
        }
    }

    // Repeat each case so the bytecode compiler sees the same input twice.
    for (int pass = 0; pass < 2; ++pass) {
        std::map<std::string, long long> vars;
        ArithmeticEvaluator eval(
            [&](const std::string& name) { return vars[name]; },
            [&](const std::string& name, long long value) { vars[name] = value; });
        const std::string deep_unary(40, '-');
        counts.check(test_support::expect(eval.evaluate(deep_unary + "7") == 7,
                                          "deep unary nesting falls back cleanly"));

        std::string deep_assign;
        for (int i = 0; i < 36; ++i) {
            deep_assign += 'v';
            deep_assign += std::to_string(i);
            deep_assign += '=';
        }
        deep_assign += '9';
        counts.check(test_support::expect(
            eval.evaluate(deep_assign) == 9 && vars["v0"] == 9 && vars["v35"] == 9,
            "deep chained assignment falls back cleanly"));

        std::string many_ops = "1";
        for (int i = 0; i < 70; ++i) {
            many_ops += "+1";
        }
        counts.check(test_support::expect(eval.evaluate(many_ops) == 71,
                                          "expressions over 64 ops fall back cleanly"));

        // A variable read can reenter the same expression.
        int depth = 0;
        const std::string reentrant_expr = "(r + 1) * 2";
        ArithmeticEvaluator reentrant_eval(
            [&](const std::string&) -> long long {
                if (depth++ == 0) {
                    return reentrant_eval.evaluate(reentrant_expr);
                }
                return 3;
            },
            [](const std::string&, long long) {});
        counts.check(test_support::expect(reentrant_eval.evaluate(reentrant_expr) == 18,
                                          "reentrant cached bytecode evaluation succeeds"));

        // LLONG_MIN / -1 and LLONG_MIN % -1 wrap cleanly in cached bytecode.
        vars["minv"] = LLONG_MIN;
        vars["neg1"] = -1;
        counts.check(test_support::expect(eval.evaluate("(minv / neg1) + 0") == LLONG_MIN &&
                                              eval.evaluate("(minv % neg1) + 0") == 0,
                                          "LLONG_MIN division and modulo by -1 wrap safely"));

        // Exercise the fast function-pointer constructor directly.
        struct FastState {
            long long a = 6;
            long long b = 7;
        } fast_state;
        ArithmeticEvaluator fast_eval(
            &fast_state,
            [](void* ctx, std::string_view name) -> long long {
                const auto* st = static_cast<const FastState*>(ctx);
                return name == "a" ? st->a : st->b;
            },
            [](void* ctx, std::string_view name, long long val) {
                auto* st = static_cast<FastState*>(ctx);
                if (name == "a") {
                    st->a = val;
                } else {
                    st->b = val;
                }
            });
        counts.check(test_support::expect(fast_eval.evaluate("a += b") == 13 &&
                                              fast_state.a == 13 &&
                                              fast_eval.evaluate("(a * 2) - b") == 19,
                                          "fast callback constructor evaluates simple and cached"));
    }
}

void test_integer_programs(test_support::Counts& counts) {
    const auto evaluate = [](const std::string& expression, long long x, long long y) {
        std::vector<std::string> effects;
        ArithmeticEvaluator evaluator(
            [&](const std::string& name) {
                effects.push_back(name);
                return name == "x" ? x : y;
            },
            [&](const std::string& name, long long value) {
                effects.push_back(name + "=" + std::to_string(value));
                (name == "x" ? x : y) = value;
            });
        std::optional<long long> result;
        std::string error;
        try {
            result = evaluator.evaluate(expression);
        } catch (const ArithmeticError& e) {
            error = e.what();
        }
        return std::make_tuple(result, x, y, error, effects);
    };
    // Parentheses skip the simple evaluator. Padding keeps the expression above the cache limit.
    const std::string padding(1024, ' ');
    for (const char* op : {"+", "-",  "*",  "/",  "%",  "<",  "<=",  ">",   ">=",  "==", "!=",
                           "=", "+=", "-=", "*=", "/=", "%=", "+ +", "- -", "+++", "---"}) {
        const std::string expression = std::string("x") + op + "y";
        std::string direct = padding;
        direct.append("(").append(expression).append(")");
        for (long long x : {LLONG_MIN, -7LL, 0LL, 7LL, LLONG_MAX}) {
            for (long long y : {-1LL, 0LL, 1LL, 3LL, LLONG_MAX}) {
                const bool same = evaluate(expression, x, y) == evaluate(direct, x, y);
                if (!counts.check(same)) {
                    (void)std::fprintf(stderr, "[FAIL] %s with x=%lld and y=%lld\n",
                                       expression.c_str(), x, y);
                }
            }
        }
    }

    const auto compare = [&](const std::string& expression) {
        const std::string padded = padding + expression;
        for (int pass = 0; pass < 4; ++pass) {
            for (long long x : {LLONG_MIN, -1LL, 0LL, 1LL, 3LL, LLONG_MAX}) {
                const auto direct = evaluate(padded, x, 3);
                if (!counts.check(evaluate(expression, x, 3) == direct)) {
                    (void)std::fprintf(stderr, "[FAIL] %s with x=%lld\n", expression.c_str(), x);
                }
            }
        }
    };
    // Compare the first parse and repeated cache hits with the uncached result.
    for (const char* expression : {"x + y * 3",
                                   "x % 2 ? (y += x) : (y *= 2)",
                                   "x && (y = 3)",
                                   "x || (y ^= 4)",
                                   "x = y = 7",
                                   "x <<= y + 1",
                                   "(x=2) + (y=x*3)",
                                   "y / (x - 1)",
                                   "y % (x + 1)",
                                   "x && (y / 0)",
                                   "x ? y : (1/0)",
                                   "x + 0x10 - 010",
                                   "(x * y + 3) & 255",
                                   "++x + y",
                                   "--x + y",
                                   "x++",
                                   "x--",
                                   "x++ + y",
                                   "x-- - y",
                                   "+ ++x - y",
                                   "- --x + y",
                                   "(+x) + (-y)",
                                   "x += ++y",
                                   "y -= --x",
                                   "x++y",
                                   "x--y",
                                   "x+++y",
                                   "x---y",
                                   "x+ +y",
                                   "x- -y",
                                   "x**y",
                                   "y**x",
                                   "(y ** x) + 2",
                                   "2 ** 3 ** x   + y",
                                   "x < 0 ? 4 ** x : y",
                                   "x >= 0 || (y ** x)",
                                   "(x = -1, y ** x) * 2",
                                   "x **= y",
                                   "x=1,y=2",
                                   "2#101 + x",
                                   "16#FF - x",
                                   "x && (y = 2#10)",
                                   "x ? (y = 1) : (y = 2)",
                                   "x == 0 ? 7 : (y /= x)",
                                   "x || (y = 4, y + 1)",
                                   "x && (y ** 2)",
                                   "(x << y) ^ (x >> 2)",
                                   "x == y || (x &= ~y)",
                                   "x ? y : (1 + )",
                                   "0 && ++x",
                                   "x ? y++ : --y"}) {
        compare(expression);
    }

    // Cross the limits of 64 instructions and 512 bytes.
    std::string sum = "(++x)";
    for (int i = 1; i <= 32; ++i) {
        sum += "+1";
        if (i >= 31) {
            compare(sum);
            compare("y=" + sum);
        }
    }
    for (size_t size : {511U, 512U, 513U}) {
        for (const std::string expression : {"(++x) + y", "y ** x + 2", "x ? (y += 2) : --y"}) {
            compare(std::string(size - expression.size(), ' ') + expression);
        }
    }
}

void test_resolved_targets(test_support::Counts& counts) {
    struct State {
        int resolutions = 0;
        std::map<std::string, long long> variables;
        ArithmeticEvaluator* nested = nullptr;
    } state;
    ArithmeticEvaluator evaluator(
        &state,
        [](void* context, std::string_view name) {
            return static_cast<State*>(context)->variables.at(std::string(name));
        },
        [](void* context, std::string_view name, long long value) {
            static_cast<State*>(context)->variables[std::string(name)] = value;
        },
        [](void* context, std::string_view name) {
            auto& current = *static_cast<State*>(context);
            const int index = current.resolutions++;
            if (current.nested && name == "a[computed]") {
                return "a[" + std::to_string(current.nested->evaluate("1 + 1")) + "]";
            }
            return name == "a[next]" ? "a[" + std::to_string(index) + "]" : std::string(name);
        });
    for (int round = 0; round < 3; ++round) {
        state = {0, {{"a[0]", 2}, {"a[1]", 3}, {"a[2]", 4}}};
        counts.check(
            test_support::expect(evaluator.evaluate("a[next] += a[next] * a[next]") == 14 &&
                                     state.resolutions == 3 && state.variables.at("a[0]") == 14,
                                 "later subscripts preserve the first target"));
        state.resolutions = 0;
        counts.check(test_support::expect(
            evaluator.evaluate("a[next] = a[next] = a[2]") == 4 && state.resolutions == 3 &&
                state.variables.at("a[0]") == 4 && state.variables.at("a[1]") == 4,
            "chained assignments keep both targets"));
        state.resolutions = 0;
        counts.check(test_support::expect(evaluator.evaluate("0 && a[next]") == 0 &&
                                              evaluator.evaluate("1 || a[next]") == 1 &&
                                              state.resolutions == 0,
                                          "short circuit operators skip subscript resolution"));
        bool rejected = false;
        try {
            (void)evaluator.evaluate("a[next] /= 0");
        } catch (const ArithmeticError&) {
            rejected = true;
        }
        counts.check(test_support::expect(
            rejected && state.resolutions == 1 && state.variables.at("a[0]") == 4,
            "division by zero preserves the target"));
    }
    state = {0, {{"a[0]", 2}, {"a[2]", 5}}, &evaluator};
    std::optional<long long> result;
    try {
        result = evaluator.evaluate("a[next] += a[computed] * 3");
    } catch (const ArithmeticError& error) {
        (void)std::fprintf(stderr, "%s\n", error.what());
    }
    counts.check(test_support::expect(
        result == 17 && state.variables.at("a[0]") == 17 && state.resolutions == 2,
        "a nested subscript preserves the outer expression and target"));
}

void test_nested_arithmetic(test_support::Counts& counts) {
    long long saved = 0;
    ArithmeticEvaluator evaluator(
        [&, sequence = 0LL](const std::string& name) mutable -> long long {
            if (name == "nested") {
                return evaluator.evaluate("(1+2)*3");
            }
            if (name == "recover") {
                try {
                    (void)evaluator.evaluate("0 && (1 + )");
                } catch (const ArithmeticError&) {
                    return 4;
                }
                return -1;
            }
            if (name == "pair") {
                return evaluator.evaluate("step + step");
            }
            return name == "step" ? ++sequence : 4;
        },
        [&](const std::string&, long long value) {
            saved = value;
            (void)evaluator.evaluate("4-2");
        });
    const auto check = [&](const char* expression, long long expected) {
        std::optional<long long> result;
        try {
            result = evaluator.evaluate(expression);
        } catch (const ArithmeticError& error) {
            (void)std::fprintf(stderr, "%s\n", error.what());
        }
        counts.check(test_support::expect(result == expected, expression));
    };
    check("nested + a[i] * 2", 17);
    check("a[i] + nested * 2", 22);
    check("recover + a[i] * 3", 16);
    check("recover + x", 8);
    check("(a[i]=nested) + 1", 10);
    counts.check(test_support::expect(saved == 9, "a nested read supplies the assignment value"));
    check("(a[i]=7) + 1", 8);
    counts.check(test_support::expect(saved == 7, "a nested write preserves the assignment value"));
    check("pair + step", 6);
    check("nested + a[i] * 2", 17);
    check("nested * 2 + 1", 19);

    // The callback can enter the same evaluator while the outer expression holds a target.
    const std::string text = "(++x) + y * 3";
    bool inside = false;
    ArithmeticEvaluator recursive(
        [&](const std::string& name) -> long long {
            if (name == "y") {
                return 2;
            }
            if (inside) {
                return 4;
            }
            inside = true;
            const auto nested = recursive.evaluate(text);
            inside = false;
            return nested;
        },
        [&](const std::string&, long long value) { saved = value; });
    for (int pass = 0; pass < 6; ++pass) {
        saved = 0;
        counts.check(test_support::expect(recursive.evaluate(text) == 18 && saved == 12,
                                          "a recursive evaluation preserves both increments"));
    }

    // The last callback competes for the same cache entry as 256 active evaluations.
    const std::string repeated = "next + ++x * 2";
    const auto slot = [](std::string_view text) {
        return std::hash<std::string_view>{}(text) % 32;
    };
    std::string collision = "x + 1";
    for (int i = 0; slot(collision) != slot(repeated) && i < 4096; ++i) {
        collision = "x + 1 + 0 * " + std::to_string(i);
    }
    counts.check(test_support::expect(slot(collision) == slot(repeated),
                                      "find an arithmetic cache collision"));
    int remaining = 0;
    int writes = 0;
    ArithmeticEvaluator deep(
        [&](const std::string& name) -> long long {
            if (name == "x") {
                return 1;
            }
            if (remaining == 0) {
                return 0;
            }
            --remaining;
            if (remaining == 0) {
                (void)deep.evaluate(collision);
                return deep.evaluate(collision);
            }
            return deep.evaluate(repeated);
        },
        [&](const std::string&, long long) { ++writes; });
    (void)deep.evaluate(repeated);
    (void)deep.evaluate(repeated);
    remaining = 256;
    writes = 0;
    counts.check(test_support::expect(deep.evaluate(repeated) == 1026 && writes == 256,
                                      "an active program survives a nested cache collision"));
}

void test_arithmetic_errors_and_recovery(test_support::Counts& counts) {
    ArithmeticEvaluator evaluator([](const std::string&) { return 20; },
                                  [](const std::string&, long long) {});
    for (const char* expression :
         {"2#2", "08", "65#1", "1 / 0", "1 % 0", "(1 + 2) / 0", "(1 + 2) % 0", "2 ** -1", "(2 + 3",
          "2 +", "(x+1)=4", "2 3", "*", "x++y", "x--y", "(x++y)", "(x--y)"}) {
        bool rejected = false;
        try {
            (void)evaluator.evaluate(expression);
        } catch (const std::runtime_error&) {
            rejected = true;
        }
        counts.check(test_support::expect(rejected, expression));
    }

    counts.check(test_support::expect(evaluator.evaluate(std::string(128, '!') + "1") == 1,
                                      "arithmetic accepts 128 nested operators"));
    for (const char* prefix : {"(", "!", "x=", "1**", "0?1:"}) {
        std::string nested(513, ' ');
        for (int i = 0; i < 129; ++i) {
            nested += prefix;
        }
        nested += '1';
        if (prefix[0] == '(') {
            nested.append(129, ')');
        }
        bool limited = false;
        try {
            (void)evaluator.evaluate(nested);
        } catch (const std::runtime_error& error) {
            limited =
                std::string_view(error.what()).find("nesting limit") != std::string_view::npos;
        }
        counts.check(
            test_support::expect(limited, "limit arithmetic nesting in the fallback parser"));
    }
    counts.check(test_support::expect(evaluator.evaluate("-1") == -1,
                                      "a new expression reads its own leading operator"));
    const std::string expression = "(3+4)*5+7";
    counts.check(test_support::expect(evaluator.evaluate(expression) == 42,
                                      "arithmetic precedence workload"));
    volatile long long result = 0;
    test_support::report_function_time("ArithmeticEvaluator::evaluate", "precedence",
                                       [&] { result = evaluator.evaluate(expression); });
    (void)result;

    std::map<std::string, long long> state = {{"a", 300}, {"b", 5}, {"c", 10}};
    ArithmeticEvaluator stateful(
        [&](const std::string& name) { return state[name]; },
        [&](const std::string& name, long long value) { state[name] = value; });
    const std::string compound_expr = "((a & 255) ^ (b << 2)) ? (c += 3) : (c -= 1)";
    counts.check(test_support::expect(stateful.evaluate(compound_expr) == 13 && state["c"] == 13,
                                      "arithmetic bitwise and ternary workload"));
    state["c"] = 10;
    volatile long long compound_result = 0;
    test_support::report_function_time("ArithmeticEvaluator::evaluate", "bitwise_and_ternary", [&] {
        state["c"] = 10;
        compound_result = stateful.evaluate(compound_expr);
    });
    (void)compound_result;

    // Benchmark hot loop compound assignment and multi-clause modulo filter.
    struct LoopVars {
        long long total = 0;
        long long step = 3;
        long long product = 1260;
        long long first = 21;
        long long second = 60;
    } loop_vars;
    ArithmeticEvaluator fast_loop(
        &loop_vars,
        [](void* ctx, std::string_view name) -> long long {
            const auto* v = static_cast<const LoopVars*>(ctx);
            if (name == "total") {
                return v->total;
            }
            if (name == "step") {
                return v->step;
            }
            if (name == "product") {
                return v->product;
            }
            if (name == "first") {
                return v->first;
            }
            return v->second;
        },
        [](void* ctx, std::string_view name, long long val) {
            auto* v = static_cast<LoopVars*>(ctx);
            if (name == "total") {
                v->total = val;
            }
        });
    const std::string add_assign_expr = "total += step";
    counts.check(
        test_support::expect(fast_loop.evaluate(add_assign_expr) == 3 && loop_vars.total == 3,
                             "simple compound assignment workload"));
    volatile long long loop_result = 0;
    test_support::report_function_time("ArithmeticEvaluator::evaluate", "simple_compound_assign",
                                       [&] {
                                           loop_vars.total = 0;
                                           loop_result = fast_loop.evaluate(add_assign_expr);
                                       });

    const std::string mod_filter_expr =
        "(product - first - second) % 9 || (first % 10 == 0 && second % 10 == 0)";
    counts.check(test_support::expect(fast_loop.evaluate(mod_filter_expr) == 0,
                                      "modulo filter workload returns 0 for vampire candidate"));
    test_support::report_function_time("ArithmeticEvaluator::evaluate", "vampire_mod_filter",
                                       [&] { loop_result = fast_loop.evaluate(mod_filter_expr); });
    (void)loop_result;
}

}  // namespace

int main() {
    test_support::Counts counts;
    test_arithmetic_cases(counts);
    test_floating_operands(counts);
    test_integer_programs(counts);
    test_resolved_targets(counts);
    test_nested_arithmetic(counts);
    test_arithmetic_errors_and_recovery(counts);
    counts.report();
    return counts.failed == 0 ? 0 : 1;
}
