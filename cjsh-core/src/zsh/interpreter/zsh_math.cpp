/*
  zsh_math.cpp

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

// Darwin declares lgamma_r only for reentrant code.
#if defined(__APPLE__) && !defined(_REENTRANT)
#define _REENTRANT 1
#endif

#include "arithmetic_evaluator.h"

#include <math.h>  // IWYU pragma: keep
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <limits>
#include <random>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "parser_utils.h"
#include "string_utils.h"
#include "variable_manager.h"
#include "zsh_modules.h"

namespace {

template <class Integer>
Integer to_integer(double value) {
    if (std::isnan(value)) {
        return 0;
    }
    if (value >= static_cast<double>(std::numeric_limits<Integer>::max())) {
        return std::numeric_limits<Integer>::max();
    }
    if (value <= static_cast<double>(std::numeric_limits<Integer>::min())) {
        return std::numeric_limits<Integer>::min();
    }
    return static_cast<Integer>(value);
}

struct Function {
    std::string_view feature;
    double (*unary)(double) = nullptr;
    double (*binary)(double, double) = nullptr;
};

constexpr Function functions[] = {
    {"f:abs", std::fabs},
    {"f:acos", std::acos},
    {"f:acosh", std::acosh},
    {"f:asin", std::asin},
    {"f:asinh", std::asinh},
    {"f:atan", std::atan, std::atan2},
    {"f:atanh", std::atanh},
    {"f:cbrt", std::cbrt},
    {"f:ceil", std::ceil},
    {"f:copysign", nullptr, std::copysign},
    {"f:cos", std::cos},
    {"f:cosh", std::cosh},
    {"f:erf", std::erf},
    {"f:erfc", std::erfc},
    {"f:exp", std::exp},
    {"f:expm1", std::expm1},
    {"f:fabs", std::fabs},
    {"f:float", [](double x) { return x; }},
    {"f:floor", std::floor},
    {"f:fmod", nullptr, std::fmod},
    {"f:gamma", std::tgamma},
    {"f:hypot", nullptr, std::hypot},
    {"f:ilogb"},
    {"f:int"},
    {"f:j0", ::j0},
    {"f:j1", ::j1},
    {"f:jn", nullptr, [](double n, double x) { return ::jn(to_integer<int>(n), x); }},
    {"f:ldexp", nullptr, [](double x, double n) { return std::ldexp(x, to_integer<int>(n)); }},
    {"f:lgamma"},
    {"f:log", std::log},
    {"f:log10", std::log10},
    {"f:log1p", std::log1p},
    {"f:log2", std::log2},
    {"f:logb", std::logb},
    {"f:nextafter", nullptr, std::nextafter},
    {"f:rand48"},
    {"f:rint", std::rint},
    {"f:scalb", nullptr, [](double x, double n) { return std::scalbn(x, to_integer<int>(n)); }},
    {"f:signgam"},
    {"f:sin", std::sin},
    {"f:sinh", std::sinh},
    {"f:sqrt", std::sqrt},
    {"f:tan", std::tan},
    {"f:tanh", std::tanh},
    {"f:y0", ::y0},
    {"f:y1", ::y1},
    {"f:yn", nullptr, [](double n, double x) { return ::yn(to_integer<int>(n), x); }},
};

using Seed = std::array<unsigned short, 3>;

Seed make_seed(std::string_view value) {
    Seed seed{};
    if (value.size() == 12) {
        bool valid = true;
        for (auto& word : seed) {
            const auto* end = value.data() + 4;
            const auto parsed = std::from_chars(value.data(), end, word, 16);
            if (parsed.ec != std::errc{} || parsed.ptr != end) {
                valid = false;
                break;
            }
            value.remove_prefix(4);
        }
        if (valid) {
            return seed;
        }
    }
    std::random_device random;
    for (auto& word : seed) {
        word = static_cast<unsigned short>(random());
    }
    return seed;
}

double next_rand48(Seed& seed) {
    // Zsh stores the low word of the POSIX rand48 state first.
    using Rand48 = std::linear_congruential_engine<std::uint64_t, 0x5deece66dULL, 11, 1ULL << 48>;
    Rand48 generator(seed[0] | (std::uint64_t{seed[1]} << 16) | (std::uint64_t{seed[2]} << 32));
    const auto value = generator();
    seed = {static_cast<unsigned short>(value), static_cast<unsigned short>(value >> 16),
            static_cast<unsigned short>(value >> 32)};
    return std::ldexp(static_cast<double>(value), -48);
}

double random_value(ZshModules::MathState& math, VariableManager& variables, std::string name) {
    if (name.empty()) {
        if (!math.random_seed) {
            math.random_seed = make_seed({});
        }
        return next_rand48(*math.random_seed);
    }
    if (name.find_first_not_of("0123456789") == std::string::npos) {
        name = "argv[" + name + "]";
    } else if (!is_valid_identifier(name)) {
        throw ArithmeticError(name + ": expected a parameter name");
    }
    Seed seed = make_seed(variables.get_variable_value(name));
    const double result = next_rand48(seed);
    char encoded[13];
    (void)std::snprintf(encoded, sizeof(encoded), "%04x%04x%04x", static_cast<unsigned>(seed[0]),
                        static_cast<unsigned>(seed[1]), static_cast<unsigned>(seed[2]));
    if (!variables.assign_variable(name, encoded)) {
        throw ArithmeticError(name + ": cannot assign the seed");
    }
    return result;
}

}  // namespace

std::vector<std::string_view> ZshModules::math_features() {
    std::vector<std::string_view> names;
    for (const auto& function : functions) {
        names.push_back(function.feature);
    }
    return names;
}

ArithmeticEvaluator::Value ArithmeticEvaluator::zsh_function(unsigned depth,
                                                             std::string_view name) {
    // rand48 takes the name of the parameter that holds its seed.
    std::array<Value, 2> args;
    size_t count = 0;
    std::string seed;
    if (name == "rand48") {
        const auto close = text_.find(')', pos_);
        if (close == std::string_view::npos) {
            fail("missing ')'");
        }
        seed =
            string_utils::trim_ascii_whitespace_copy(std::string(text_.substr(pos_, close - pos_)));
        pos_ = close + 1;
    } else {
        while (!accept(Op::RParen)) {
            const auto argument = assignment(depth + 1);
            if (count < args.size()) {
                args[count] = argument;
            }
            ++count;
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
    const auto function = std::lower_bound(std::begin(functions), std::end(functions), name,
                                           [](const Function& entry, std::string_view target) {
                                               return entry.feature.substr(2) < target;
                                           });
    auto* modules = floating_->modules;
    if (!modules || function == std::end(functions) || function->feature.substr(2) != name ||
        !modules->enabled("zsh/mathfunc", function->feature)) {
        throw ArithmeticError("unknown function: " + std::string(name));
    }
    if (name == "rand48" && floating_->variables) {
        return {0, {}, random_value(modules->math, *floating_->variables, std::move(seed))};
    }
    if (name == "signgam" && count == 0) {
        return {modules->math.gamma_sign, {}};
    }
    const double x = args[0].real.value_or(static_cast<double>(args[0].number));
    if (count == 2 && function->binary) {
        const double y = args[1].real.value_or(static_cast<double>(args[1].number));
        return {0, {}, function->binary(x, y)};
    }
    if (count == 1) {
        if (name == "abs" && !args[0].real) {
            const auto n = args[0].number;
            return {n < 0 && n != std::numeric_limits<long long>::min() ? -n : n, {}};
        }
        if (name == "int") {
            return {to_integer<long long>(x), {}};
        }
        if (name == "ilogb") {
            return {std::ilogb(x), {}};
        }
        if (name == "lgamma") {
            // The macOS SDK declares lgamma_r in <math.h> when we define _REENTRANT.
            // NOLINTNEXTLINE(misc-include-cleaner)
            return {0, {}, ::lgamma_r(x, &modules->math.gamma_sign)};
        }
        if (function->unary) {
            return {0, {}, function->unary(x)};
        }
    }
    throw ArithmeticError("wrong number of arguments: " + std::string(name));
}
