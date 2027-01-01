/*
  printf_command.cpp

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

#include "printf_command.h"

#include "builtin_help.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <cwchar>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <vector>

#include "arithmetic_evaluator.h"
#include "echo_command.h"
#include "error_out.h"
#include "interpreter.h"
#include "parser_utils.h"
#include "readonly_command.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"

namespace {

static int exit_status = 0;
static bool output_stopped = false;
// Capture output for a variable or command substitution. A null pointer selects standard output.
static std::string* capture = nullptr;

class ScopedPrintfCapture {
   public:
    explicit ScopedPrintfCapture(std::string& output) : previous_(capture) {
        capture = &output;
    }
    ~ScopedPrintfCapture() {
        capture = previous_;
    }

   private:
    std::string* previous_;
};

static void printf_write(std::string_view text) {
    if (capture != nullptr) {
        capture->append(text);
    } else {
        (void)fwrite(text.data(), 1, text.size(), stdout);
    }
}

static void printf_putchar(int value) {
    if (capture != nullptr) {
        capture->push_back(static_cast<char>(value));
    } else {
        (void)fputc(value, stdout);
    }
}

static void print_text(std::string_view text, char conversion, std::string_view flags, int width,
                       std::optional<int> precision) {
    if (conversion == 'c') {
        size_t bytes = 1;
        if (text.empty()) {
            text = std::string_view("\0", 1);
        }
        text = text.substr(0, bytes);
    } else if (precision) {
        text = text.substr(0, static_cast<size_t>(*precision));
    }
    const bool left = width < 0 || flags.find('-') != std::string_view::npos;
    const size_t size = conversion == 'c' ? 1 : text.size();
    const size_t field = static_cast<size_t>(std::abs(width));
    const bool zero = !left && flags.find('0') != std::string_view::npos &&
                      config::dialect_policy().builtin.multibyte_printf &&
                      (conversion == 'c' || conversion == 'q');
    const std::string_view fill =
        zero ? "00000000000000000000000000000000" : "                                ";
    if (left) {
        printf_write(text);
    }
    for (size_t n = size; n < field; n += fill.size()) {
        printf_write(fill.substr(0, field - n));
    }
    if (!left) {
        printf_write(text);
    }
}

constexpr long long kMaxPrintfFieldWidth = 1'000'000;
constexpr long long kMaxPrintfPrecision = 1'000'000;
constexpr long long kMaxPrintfPositionalIndex = 1024;

std::time_t shell_start_time() {
    static const std::time_t kStart = std::time(nullptr);
    return kStart;
}

static void report_format_error(const std::string& message) {
    print_error({ErrorType::INVALID_ARGUMENT, "printf", message, {}});
    exit_status = 1;
}

static inline bool is_octal_digit(char c) {
    return c >= '0' && c <= '7';
}

static inline int from_octal(char c) {
    return c - '0';
}

static void verify_numeric(const char* s, const char* end, const PrintfRules& rules) {
    if (rules.numeric_error) {
        if (s == end || *end != '\0' || errno != 0) {
            const int error = errno;
            rules.numeric_error(s, static_cast<size_t>(end - s), error);
            exit_status = 1;
        }
        return;
    }
    if (s == end) {
        print_error({ErrorType::INVALID_ARGUMENT,
                     "printf",
                     std::string("expected a numeric value: ") + s,
                     {}});
        exit_status = 1;
    } else if (errno != 0) {
        print_error({ErrorType::INVALID_ARGUMENT, "printf", std::string(s), {}});
        exit_status = 1;
    } else if (*end != '\0') {
        print_error({ErrorType::INVALID_ARGUMENT,
                     "printf",
                     std::string("value not completely converted: ") + s,
                     {}});
        exit_status = 1;
    }
}

template <typename Numeric, typename Parser>
Numeric parse_printf_numeric(const char* s, const PrintfRules& rules, Parser parse) {
    if (!s || !*s) {
        return Numeric{};
    }

    char* end = nullptr;
    Numeric val{};

    if (*s == '"' || *s == '\'') {
        if (s[1] == '\0') {
            return Numeric{};
        }
        char quote = *s;
        const auto ch = static_cast<unsigned char>(*++s);
        val = static_cast<Numeric>(ch);

        if (rules.multibyte_characters && MB_CUR_MAX > 1 && *(s + 1) && *(s + 1) != quote) {
            mbstate_t mbstate;
            (void)memset(&mbstate, 0, sizeof(mbstate));
            wchar_t wc;
            size_t slen = strlen(s);
            size_t bytes = mbrtowc(&wc, s, slen, &mbstate);
            if (bytes > 0 && bytes != (size_t)-1 && bytes != (size_t)-2) {
                val = static_cast<Numeric>(wc);
            }
        }

    } else if (shell && config::dialect_policy().builtin.multibyte_printf) {
        if constexpr (std::is_integral_v<Numeric>) {
        }
        try {
            std::optional<double> real;
            const auto integer = shell->get_interpreter()->evaluate_arithmetic_expression(s, &real);
            if constexpr (std::is_floating_point_v<Numeric>) {
                return real ? static_cast<Numeric>(*real) : static_cast<Numeric>(integer);
            }
            return static_cast<Numeric>(real ? ArithmeticEvaluator::integer(*real) : integer);
        } catch (const ArithmeticError& error) {
            report_format_error(error.what());
            return Numeric{};
            s += std::strspn(s, " \t\n");
            if (*s == '-') {
                ++s;
            }
            if constexpr (std::is_integral_v<Numeric>) {
                return static_cast<Numeric>(std::strtoll(s, &end, 10));
            }
            return static_cast<Numeric>(parse(s, &end));
        }
    } else {
        errno = 0;
        val = static_cast<Numeric>(parse(s, &end));
        verify_numeric(s, end, rules);
    }
    return val;
}

static intmax_t vstrtoimax(const char* s, const PrintfRules& rules) {
    if ((s[0] >= '1' && s[0] <= '9') || (s[0] == '0' && s[1] == '\0')) {
        intmax_t value = 0;
        const auto parsed = std::from_chars(s, s + std::strlen(s), value);
        if (parsed.ec == std::errc() && *parsed.ptr == '\0') {
            return value;
        }
    }
    return parse_printf_numeric<intmax_t>(
        s, rules, [](const char* value, char** end) { return strtoll(value, end, 0); });
}

static uintmax_t vstrtoumax(const char* s, const PrintfRules& rules) {
    if (config::dialect_policy().builtin.multibyte_printf) {
        std::string_view digits(s);
        if (!digits.empty() && digits.front() == '+') {
            digits.remove_prefix(1);
        }
        int base = 10;
        if (digits.substr(0, 2) == "0x" || digits.substr(0, 2) == "0X") {
            base = 16;
            digits.remove_prefix(2);
        } else if (digits.substr(0, 2) == "0b" || digits.substr(0, 2) == "0B") {
            base = 2;
            digits.remove_prefix(2);
        }
        if (const auto value = ArithmeticEvaluator::zsh_literal(digits, base, true)) {
            return *value;
        }
    }
    return parse_printf_numeric<uintmax_t>(
        s, rules, [](const char* value, char** end) { return strtoull(value, end, 0); });
}

static long double vstrtold(const char* s, const PrintfRules& rules) {
    return parse_printf_numeric<long double>(
        s, rules, [](const char* value, char** end) { return strtold(value, end); });
}

static void print_esc_char(char c) {
    switch (c) {
        case 'a':
            printf_putchar('\a');
            break;
        case 'b':
            printf_putchar('\b');
            break;
        case 'c':
            output_stopped = true;
            break;
        case 'e':
        case 'E':
            printf_putchar('\x1B');
            break;
        case 'f':
            printf_putchar('\f');
            break;
        case 'n':
            printf_putchar('\n');
            break;
        case 'r':
            printf_putchar('\r');
            break;
        case 't':
            printf_putchar('\t');
            break;
        case 'v':
            printf_putchar('\v');
            break;
        default:
            printf_putchar(c);
            break;
    }
}

static int print_esc(const char* escstart, bool octal_0) {
    const char* p = escstart + 1;
    int esc_value = 0;
    int esc_length;

    const bool zsh = config::dialect_policy().builtin.multibyte_printf;

    if ((zsh && (*p == '"' || *p == 'E')) ||
        (!config::dialect_policy().builtin.extended_escapes && *p && strchr("xUuE\"", *p))) {
        printf_putchar('\\');
        printf_putchar(*p++);
    } else if (*p == 'x') {
        for (esc_length = 0, ++p; esc_length < 2 && is_hex_digit(*p); ++esc_length, ++p) {
            esc_value = esc_value * 16 + from_hex_digit(*p);
        }
        if (esc_length == 0 && !zsh) {
            print_error({ErrorType::INVALID_ARGUMENT,
                         "printf",
                         "missing hexadecimal number in escape",
                         {}});
            exit_status = 1;
            output_stopped = true;
            return static_cast<int>(p - escstart - 1);
        }
        printf_putchar(esc_value);
    } else if (is_octal_digit(*p)) {
        for (esc_length = 0, p += octal_0 && *p == '0'; esc_length < 3 && is_octal_digit(*p);
             ++esc_length, ++p) {
            esc_value = esc_value * 8 + from_octal(*p);
        }
        printf_putchar(esc_value);
    } else if (*p != '\0' &&
               (strchr("\\abEefnrtv", *p) != nullptr || *p == (octal_0 || zsh ? 'c' : '"'))) {
        // Only a %b operand stops the output with \c, as in Bash. Only the format
        // reads \" as a quote, as in Bash.
        print_esc_char(*p++);
    } else if (*p == 'u' || *p == 'U') {
        char esc_char = *p;
        uint32_t uni_value = 0;
        const int max_digits = esc_char == 'u' ? 4 : 8;

        for (esc_length = 0, ++p; esc_length < max_digits && is_hex_digit(*p); ++esc_length, ++p) {
            uni_value = uni_value * 16 + static_cast<uint32_t>(from_hex_digit(*p));
        }

        if (esc_length == 0 && !zsh) {
            print_error({ErrorType::INVALID_ARGUMENT,
                         "printf",
                         "missing hexadecimal number in escape",
                         {}});
            exit_status = 1;
            output_stopped = true;
            return static_cast<int>(p - escstart - 1);
        }

        std::string character;
        append_utf8(character, uni_value);
        for (const char byte : character) {
            printf_putchar(byte);
        }
    } else {
        printf_putchar('\\');
        if (*p) {
            printf_putchar(*p);
            p++;
        }
    }
    return static_cast<int>(p - escstart - 1);
}

static void print_esc_string(const std::string& value) {
    if (config::dialect_policy().builtin.multibyte_printf ||
        !config::dialect_policy().builtin.extended_escapes) {
        std::string decoded;
        output_stopped = !append_echo_escapes(decoded, value);
        printf_write(decoded);
        return;
    }
    for (const char* str = value.c_str(); *str && !output_stopped; str++) {
        if (*str == '\\') {
            str += print_esc(str, true);
        } else {
            printf_putchar(*str);
        }
    }
}

static std::string shell_escape(const std::string& str) {
    if (config::dialect_policy().builtin.extended_printf_formats) {
        return cjsh_env::quote_backslash_value(str);
    }

    bool needs_quotes = false;

    for (char c : str) {
        if (!isalnum(static_cast<unsigned char>(c)) && c != '_' && c != '-' && c != '/' &&
            c != '.' && c != ',') {
            needs_quotes = true;
            break;
        }
    }

    if (!needs_quotes && !str.empty()) {
        return str;
    }

    std::string result;
    result.reserve(str.size() + 2);
    result += '\'';
    for (char c : str) {
        if (c == '\'') {
            result += "'\\''";
        } else {
            result += c;
        }
    }
    result += '\'';
    return result;
}

// Zsh prints nothing for a %q directive without an operand. Other dialects quote an empty word.
static std::string quoted_operand(const std::string* operand) {
    if (!operand && config::dialect_policy().builtin.multibyte_printf) {
        return {};
    }
    return shell_escape(operand ? *operand : std::string{});
}

constexpr size_t kNumericFlagVariantCount = 36;
constexpr size_t kNumericConversionCount = 13;
constexpr size_t kNumericIntegerConversionCount = 5;
constexpr size_t kNumericFormatBufferSize = 16;

using NumericFormatEntry = std::array<char, kNumericFormatBufferSize>;
using NumericFormatTable =
    std::array<std::array<NumericFormatEntry, kNumericConversionCount>, kNumericFlagVariantCount>;

constexpr std::array<char, kNumericConversionCount> kNumericConversions = {
    'd', 'o', 'u', 'x', 'X', 'a', 'A', 'e', 'E', 'f', 'F', 'g', 'G',
};

NumericFormatTable build_numeric_format_table(bool use_long_double) {
    NumericFormatTable table{};
    for (size_t flag_idx = 0; flag_idx < kNumericFlagVariantCount; ++flag_idx) {
        const size_t align = flag_idx % 3;
        const size_t sign = (flag_idx / 3) % 3;
        const bool alt = ((flag_idx / 9) % 2) != 0;
        const bool group = (flag_idx / 18) != 0;
        for (size_t conv_idx = 0; conv_idx < kNumericConversionCount; ++conv_idx) {
            const char conv = kNumericConversions[conv_idx];
            auto& entry = table[flag_idx][conv_idx];
            size_t pos = 0;
            entry[pos++] = '%';
            if (align == 1) {
                entry[pos++] = '-';
            } else if (align == 2) {
                entry[pos++] = '0';
            }
            if (sign == 1) {
                entry[pos++] = '+';
            } else if (sign == 2) {
                entry[pos++] = ' ';
            }
            if (alt) {
                entry[pos++] = '#';
            }
            if (group) {
                entry[pos++] = '\'';
            }
            entry[pos++] = '*';
            entry[pos++] = '.';
            entry[pos++] = '*';
            if (conv_idx < kNumericIntegerConversionCount) {
                entry[pos++] = 'l';
                entry[pos++] = 'l';
            } else if (use_long_double) {
                entry[pos++] = 'L';
            }
            entry[pos++] = conv;
            entry[pos] = '\0';
        }
    }
    return table;
}

const NumericFormatTable& numeric_format_table(bool use_long_double) {
    if (use_long_double) {
        static const auto extended = build_numeric_format_table(true);
        return extended;
    }
    static const auto standard = build_numeric_format_table(false);
    return standard;
}

size_t numeric_conversion_index(char conversion) {
    const char normalized = conversion == 'i' ? 'd' : conversion;
    size_t index = 0;
    for (size_t i = 0; i < kNumericConversionCount; ++i) {
        if (kNumericConversions[i] == normalized) {
            index = i;
            break;
        }
    }
    return index;
}

size_t numeric_flag_index(std::string_view flags, char conversion, bool negative_width) {
    const bool left = negative_width || flags.find('-') != std::string_view::npos;
    const bool zero = !left && flags.find('0') != std::string_view::npos;
    const bool signed_conv =
        std::string_view("diaAeEfFgG").find(conversion) != std::string_view::npos;
    const bool plus = signed_conv && flags.find('+') != std::string_view::npos;
    const bool space = signed_conv && !plus && flags.find(' ') != std::string_view::npos;
    const bool alt = std::string_view("oxXaAeEfFgG").find(conversion) != std::string_view::npos &&
                     flags.find('#') != std::string_view::npos;
    const bool group = std::string_view("diufFgG").find(conversion) != std::string_view::npos &&
                       flags.find('\'') != std::string_view::npos;
    return (left ? 1U : (zero ? 2U : 0U)) + (plus ? 3U : (space ? 6U : 0U)) + (alt ? 9U : 0U) +
           (group ? 18U : 0U);
}

template <typename T>
static void printf_value(const char* fmt, int width, int precision, T value) {
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wformat-nonliteral"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
#endif
    if (capture == nullptr) {
        (void)fprintf(stdout, fmt, width, precision, value);
    } else {
        std::array<char, 256> buffer{};
        const int length = snprintf(buffer.data(), buffer.size(), fmt, width, precision, value);
        if (length >= static_cast<int>(buffer.size())) {
            const size_t start = capture->size();
            capture->resize(start + static_cast<size_t>(length) + 1);
            (void)snprintf(capture->data() + start, static_cast<size_t>(length) + 1, fmt, width,
                           precision, value);
            capture->pop_back();
        } else if (length > 0) {
            capture->append(buffer.data(), static_cast<size_t>(length));
        }
    }
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
}

static void print_direc(std::string_view flags, char conversion, std::optional<int> field_width,
                        std::optional<int> precision, const std::string* argument,
                        const PrintfRules& rules) {
    if (conversion == 's' || conversion == 'c' || conversion == 'q') {
        print_text(argument ? std::string_view(*argument) : std::string_view{}, conversion, flags,
                   field_width.value_or(0), precision);
        return;
    }
    if (flags.empty() && !field_width && !precision && (conversion == 'd' || conversion == 'i')) {
        const long long val = argument ? vstrtoimax(argument->c_str(), rules) : 0;
        char digits[32];
        const auto parsed = std::to_chars(digits, digits + sizeof(digits), val);
        if (parsed.ec == std::errc()) {
            printf_write({digits, static_cast<size_t>(parsed.ptr - digits)});
            return;
        }
    }

    const size_t conv_idx = numeric_conversion_index(conversion);
    int width = field_width.value_or(0);
    const bool negative_width = width < 0;
    if (negative_width) {
        width = -width;
    }
    const int prec = precision.value_or(-1);
    const size_t flag_idx = numeric_flag_index(flags, conversion, negative_width);
    const char* fmt_ptr = numeric_format_table(rules.long_double)[flag_idx][conv_idx].data();

    switch (conversion) {
        case 'd':
        case 'i':
        case 'o':
        case 'u':
        case 'x':
        case 'X': {
            if (conversion == 'd' || conversion == 'i') {
                long long val = argument ? vstrtoimax(argument->c_str(), rules) : 0;
                printf_value(fmt_ptr, width, prec, val);
            } else {
                unsigned long long val = argument ? vstrtoumax(argument->c_str(), rules) : 0;
                printf_value(fmt_ptr, width, prec, val);
            }
            break;
        }
        case 'a':
        case 'A':
        case 'e':
        case 'E':
        case 'f':
        case 'F':
        case 'g':
        case 'G': {
            if (rules.long_double) {
                printf_value(fmt_ptr, width, prec,
                             argument ? vstrtold(argument->c_str(), rules) : 0.0L);
            } else {
                printf_value(
                    fmt_ptr, width, prec,
                    argument ? parse_printf_numeric<double>(argument->c_str(), rules, std::strtod)
                             : 0.0);
            }
            break;
        }
    }
}

struct arg_cursor {
    const char* f;
    bool positional_arguments;
    int curr_arg;
    int curr_s_arg;
    int end_arg;
    int direc_arg;
    bool error;
    std::string error_msg;
};

static void get_curr_arg(int pos, arg_cursor& ac) {
    ac.error = false;
    ac.error_msg.clear();
    int arg = 0;
    const char* f = ac.f;

    if (ac.positional_arguments && pos < 3 && std::isdigit(static_cast<unsigned char>(*f)) != 0) {
        long long value = 0;
        bool overflow = false;
        const char* digit_ptr = f;

        do {
            int digit = *digit_ptr - '0';
            if (!overflow) {
                if (value > (kMaxPrintfPositionalIndex - digit) / 10) {
                    overflow = true;
                } else {
                    value = value * 10 + digit;
                }
            }
            ++digit_ptr;
        } while (std::isdigit(static_cast<unsigned char>(*digit_ptr)) != 0);

        if (*digit_ptr == '$') {
            if (overflow || value <= 0 || value > kMaxPrintfPositionalIndex) {
                ac.error = true;
                ac.error_msg = "positional argument index too large";
                return;
            }
            arg = static_cast<int>(value);
            f = digit_ptr;
        }
    }

    if (arg > 0) {
        arg--;
        ac.f = f + 1;
        if (pos == 0) {
            ac.direc_arg = arg;
        }
    } else {
        arg = (pos == 0                      ? (ac.direc_arg = -1)
               : pos < 3 || ac.direc_arg < 0 ? ++ac.curr_s_arg
                                             : ac.direc_arg);
    }

    if (arg >= 0) {
        ac.curr_arg = arg;
        if (arg > ac.end_arg) {
            ac.end_arg = arg;
        }
    }
}

constexpr int kNeedsSubshell = -2;

// The numeric parser treats a leading quote as a character constant.
bool literal_printf_number(std::string_view text) {
    if (text.empty() || text.front() == '\'' || text.front() == '"') {
        return true;
    }
    if (text.front() == '-' || text.front() == '+') {
        text.remove_prefix(1);
    }
    // A later argument can require a child. Do not emit a diagnostic before that decision.
    if (text.empty() || text.size() > 18) {
        return false;
    }
    bool point = false;
    for (char c : text) {
        if (c == '.' && !point && text.size() > 1) {
            point = true;
        } else if (c < '0' || c > '9') {
            return false;
        }
    }
    return true;
}

static int print_formatted(const std::string& format, int argc, const std::string* argv,
                           bool literal_numbers_only, const PrintfRules& rules) {
    const char* const end = format.data() + format.size();
    arg_cursor ac;
    ac.positional_arguments = rules.extended_directives;
    ac.curr_arg = ac.curr_s_arg = ac.end_arg = ac.direc_arg = -1;
    ac.error = false;
    ac.error_msg.clear();

    for (ac.f = format.data(); ac.f < end && !output_stopped; ac.f++) {
        if (*ac.f == '%') {
            const char* directive = ac.f++;

            if (*ac.f == '%') {
                printf_putchar('%');
                continue;
            }

            get_curr_arg(0, ac);
            if (ac.error) {
                report_format_error(ac.error_msg);
                return -1;
            }

            if (rules.extended_directives && *ac.f == 'q') {
                get_curr_arg(3, ac);
                if (ac.error) {
                    report_format_error(ac.error_msg);
                    return -1;
                }
                printf_write(quoted_operand(
                    ac.curr_arg >= 0 && ac.curr_arg < argc ? &argv[ac.curr_arg] : nullptr));
                continue;
            }

            const char* flags_start = ac.f;
            while (*ac.f && strchr(rules.extended_directives ? "-+ #0'" : "-+ #0", *ac.f)) {
                ac.f++;
            }

            const std::string_view flags(flags_start, static_cast<size_t>(ac.f - flags_start));
            std::optional<int> field_width;
            if (*ac.f == '*') {
                ac.f++;
                get_curr_arg(1, ac);
                if (ac.error) {
                    report_format_error(ac.error_msg);
                    return -1;
                }
                long long width_value = 0;
                if (ac.curr_arg >= 0 && ac.curr_arg < argc) {
                    width_value = vstrtoimax(argv[ac.curr_arg].c_str(), rules);
                }
                // std::llabs(LLONG_MIN) overflows, so compare both bounds.
                if (width_value > kMaxPrintfFieldWidth || width_value < -kMaxPrintfFieldWidth) {
                    report_format_error("field width too large");
                    return -1;
                }
                field_width = static_cast<int>(width_value);
            } else {
                const char* width_start = ac.f;
                long long literal_width = 0;
                bool width_overflow = false;
                while (std::isdigit(static_cast<unsigned char>(*ac.f)) != 0) {
                    int digit = *ac.f - '0';
                    if (!width_overflow) {
                        if (literal_width > (kMaxPrintfFieldWidth - digit) / 10) {
                            width_overflow = true;
                        } else {
                            literal_width = literal_width * 10 + digit;
                        }
                    }
                    ++ac.f;
                }
                if (width_overflow) {
                    report_format_error("field width too large");
                    return -1;
                }
                if (ac.f != width_start) {
                    field_width = static_cast<int>(literal_width);
                }
            }

            std::optional<int> precision;
            if (*ac.f == '.') {
                ac.f++;
                if (*ac.f == '*') {
                    ac.f++;
                    get_curr_arg(2, ac);
                    if (ac.error) {
                        report_format_error(ac.error_msg);
                        return -1;
                    }
                    long long precision_value = 0;
                    if (ac.curr_arg >= 0 && ac.curr_arg < argc) {
                        precision_value = vstrtoimax(argv[ac.curr_arg].c_str(), rules);
                    }
                    if (precision_value > kMaxPrintfPrecision) {
                        report_format_error("precision too large");
                        return -1;
                    }
                    if (precision_value >= 0) {
                        precision = static_cast<int>(precision_value);
                    }
                } else {
                    long long literal_precision = 0;
                    bool precision_overflow = false;
                    while (std::isdigit(static_cast<unsigned char>(*ac.f)) != 0) {
                        int digit = *ac.f - '0';
                        if (!precision_overflow) {
                            if (literal_precision > (kMaxPrintfPrecision - digit) / 10) {
                                precision_overflow = true;
                            } else {
                                literal_precision = literal_precision * 10 + digit;
                            }
                        }
                        ++ac.f;
                    }
                    if (precision_overflow) {
                        report_format_error("precision too large");
                        return -1;
                    }
                    precision = static_cast<int>(literal_precision);
                }
            }

            while (rules.extended_directives && *ac.f && strchr("hlLjzt", *ac.f)) {
                ac.f++;
            }

            if (rules.extended_directives && !config::is_posix_mode() &&
                !config::dialect_policy().builtin.multibyte_printf && *ac.f == '(') {
                const char* fmt_start = ac.f + 1;
                const char* close_paren = std::strchr(fmt_start, ')');
                if (close_paren == nullptr || close_paren[1] != 'T') {
                    print_error({ErrorType::INVALID_ARGUMENT,
                                 "printf",
                                 "invalid conversion specification",
                                 {}});
                    return -1;
                }
                const std::string time_fmt =
                    (close_paren == fmt_start)
                        ? std::string("%X")
                        : std::string(fmt_start, static_cast<size_t>(close_paren - fmt_start));
                ac.f = close_paren + 1;
                get_curr_arg(3, ac);
                if (ac.error) {
                    report_format_error(ac.error_msg);
                    return -1;
                }
                std::time_t epoch = 0;
                if (ac.curr_arg < 0 || ac.curr_arg >= argc || argv[ac.curr_arg][0] == '\0') {
                    epoch = std::time(nullptr);
                } else {
                    const long long raw_val = vstrtoimax(argv[ac.curr_arg].c_str(), rules);
                    if (raw_val == -1) {
                        epoch = std::time(nullptr);
                    } else if (raw_val == -2) {
                        epoch = shell_start_time();
                    } else {
                        epoch = static_cast<std::time_t>(raw_val);
                    }
                }
                auto formatted = format_local_time(epoch, time_fmt).value_or("");
                print_direc(flags, 's', field_width, precision, &formatted, rules);
                continue;
            }

            const char conversion = *ac.f;
            if ((!rules.extended_directives && conversion == 'q') ||
                std::string_view("aAbcdeEfFgGioqsuxX").find(conversion) == std::string_view::npos) {
                if (rules.invalid_directive) {
                    const auto length = conversion ? static_cast<size_t>(ac.f - directive + 1) : 0;
                    exit_status = rules.invalid_directive({directive, length});
                    return 0;
                }
                print_error({ErrorType::INVALID_ARGUMENT,
                             "printf",
                             "invalid conversion specification",
                             {}});
                return -1;
            }

            get_curr_arg(3, ac);
            if (ac.error) {
                report_format_error(ac.error_msg);
                return -1;
            }

            const auto* argument =
                ac.curr_arg >= 0 && ac.curr_arg < argc ? &argv[ac.curr_arg] : nullptr;
            if (conversion == 'b') {
                if (flags.empty() && !field_width && !precision) {
                    if (argument) {
                        print_esc_string(*argument);
                    }
                    if (output_stopped) {
                        break;
                    }
                    continue;
                }
                std::string decoded;
                {
                    const ScopedPrintfCapture scoped_decode(decoded);
                    if (argument) {
                        print_esc_string(*argument);
                    }
                }
                print_text(decoded, 'b', flags, field_width.value_or(0), precision);
                if (output_stopped) {
                    break;
                }
            } else if (conversion == 'q') {
                const std::string escaped = quoted_operand(argument);
                print_text(escaped, 'q', flags, field_width.value_or(0), precision);
            } else {
                // Zsh evaluates numeric arguments as arithmetic. Expressions can assign variables.
                if (literal_numbers_only && argument && conversion != 's' && conversion != 'c' &&
                    !literal_printf_number(*argument)) {
                    return kNeedsSubshell;
                }
                print_direc(flags, conversion, field_width, precision, argument, rules);
            }

        } else if (*ac.f == '\\') {
            ac.f += print_esc(ac.f, false);
        } else {
            const char* literal_start = ac.f;
            while (ac.f + 1 < end && ac.f[1] != '%' && ac.f[1] != '\\') {
                ++ac.f;
            }
            printf_write({literal_start, static_cast<size_t>(ac.f - literal_start + 1)});
        }
    }

    return ac.end_arg + 1;
}

bool printf_format_width_bounded(std::string_view format) {
    if (format.find('*') != std::string_view::npos) {
        return false;
    }
    size_t current = 0;
    for (const char ch : format) {
        if (ch >= '0' && ch <= '9') {
            current = current * 10 + static_cast<size_t>(ch - '0');
            if (current > 64) {
                return false;
            }
        } else {
            current = 0;
        }
    }
    return true;
}

int format_output(const std::vector<std::string>& args, size_t format_index,
                  bool literal_numbers_only = false, const PrintfRules& rules = {}) {
    exit_status = 0;
    output_stopped = false;
    const std::string& format = args[format_index];
    const size_t operand_count = args.size() - (format_index + 1);
    const std::string* argv = args.data() + format_index + 1;
    int argc = static_cast<int>(operand_count);
    int args_used;
    do {
        args_used = print_formatted(format, argc, argv, literal_numbers_only, rules);
        if (args_used == kNeedsSubshell) {
            return kNeedsSubshell;
        }
        if (args_used < 0) {
            exit_status = 1;
            break;
        }
        // Missing operands count as format slots, but do not advance past argv.
        if (output_stopped || args_used >= argc) {
            break;
        }
        argc -= args_used;
        argv += args_used;
    } while (args_used > 0 && argc > 0);
    if (capture == nullptr) {
        (void)fflush(stdout);
    }
    return exit_status;
}

}  // namespace

std::optional<std::string> format_local_time(std::time_t epoch, const std::string& format) {
    tzset();
    std::tm local_tm{};
    if (localtime_r(&epoch, &local_tm) == nullptr) {
        return std::nullopt;
    }
    // The sentinel distinguishes an empty result from a short buffer.
    const std::string guarded = format + '\x01';
    size_t capacity = std::max<size_t>(64, guarded.size() * 4);
    for (int attempt = 0; attempt < 8; ++attempt) {
        std::string result(capacity, '\0');
        const auto written =
            std::strftime(result.data(), result.size(), guarded.c_str(), &local_tm);
        if (written != 0) {
            result.resize(written - 1);
            return result;
        }
        capacity *= 2;
    }
    return std::nullopt;
}

bool try_capture_printf(const std::vector<std::string>& args, std::string& output, int& status) {
    // Leave options, assignments and unbounded formats to the child.
    if (args.size() < 2 || (args[1].size() > 1 && args[1].front() == '-' && args[1] != "--")) {
        return false;
    }
    const size_t format = args[1] == "--" ? 2 : 1;
    if (format >= args.size() || !printf_format_width_bounded(args[format])) {
        return false;
    }
    output.clear();
    const ScopedPrintfCapture scoped_capture(output);
    status = format_output(args, format, config::dialect_policy().builtin.multibyte_printf);
    if (status == kNeedsSubshell) {
        output.clear();
        return false;
    }
    return true;
}

int printf_format(const std::vector<std::string>& args, size_t format_index,
                  const PrintfRules& rules) {
    return format_index < args.size() ? format_output(args, format_index, false, rules) : 2;
}

// Return the name of the variable or array in the operand of -v.
static std::string printf_target_name(const std::string& variable) {
    const size_t open_bracket = variable.find('[');
    const bool is_array_target = open_bracket != std::string::npos && variable.back() == ']' &&
                                 open_bracket > 0 && open_bracket + 1 < variable.size() - 1;
    return is_array_target ? variable.substr(0, open_bracket) : variable;
}

int printf_command(const std::vector<std::string>& args) {
    const auto before_help = builtin_options_before_help(args);
    for (size_t i = 1; i < before_help.size(); ++i) {
        const std::string& option = before_help[i];
        const std::string target = option == "-v" ? before_help[++i] : option.substr(2);
        if (!is_valid_identifier(printf_target_name(target))) {
            print_error(
                {ErrorType::INVALID_ARGUMENT, "printf", "invalid or missing variable name", {}});
            return 2;
        }
    }
    if (builtin_handle_help(
            args,
            {"Usage: printf [-v VAR] [--] FORMAT [ARGUMENT]...",
             "Format and print ARGUMENT(s) according to FORMAT.",
             "",
             "  -v VAR   store output in VAR without writing to standard output",
             "FORMAT controls the output as in C printf. Interpreted sequences:",
             "  \\\"       double quote",
             "  \\\\       backslash",
             "  \\a       alert (BEL)",
             "  \\b       backspace",
             "  \\e, \\E   escape",
             "  \\f       form feed",
             "  \\n       new line",
             "  \\r       carriage return",
             "  \\t       horizontal tab",
             "  \\v       vertical tab",
             "  \\NNN     byte with octal value NNN (1 to 3 digits)",
             "  \\xHH     byte with hexadecimal value HH (1 to 2 digits)",
             "  \\uHHHH   Unicode character with hex value HHHH (1 to 4 digits)",
             "  \\UHHHHHHHH Unicode character with hex value HHHHHHHH (1 to 8 digits)",
             "",
             "  %%       a single %",
             "  %b       ARGUMENT as a string with '\\' escapes interpreted",
             "           In ARGUMENT, \\c stops the output and \\\" is not a sequence.",
             "  %q       ARGUMENT is printed in shell-quoted format",
             "",
             "All C format specifications ending with diouxXfeEgGaAcs are supported,",
             "with ARGUMENTs converted to proper type first. Variable widths are handled."})) {
        return 0;
    }

    size_t format_index = 1;
    std::string variable;
    if (args.size() > 1 && args[1] == "-v") {
        if (config::is_posix_mode()) {
            print_error(
                {ErrorType::INVALID_ARGUMENT, "printf", "-v is not available in POSIX mode", {}});
            return 2;
        }
        if (args.size() < 3) {
            print_error(
                {ErrorType::INVALID_ARGUMENT, "printf", "invalid or missing variable name", {}});
            return 2;
        }
        variable = args[2];
        const std::string base_name = printf_target_name(variable);
        if (!is_valid_identifier(base_name)) {
            if (config::dialect_policy().builtin.multibyte_printf && shell &&
                shell->get_interpreter()) {
                auto* interpreter = shell->get_interpreter();
                if (!config::execute_command || interpreter->trace_indirection_depth()) {
                    throw InterpreterError("invalid variable name: " + variable,
                                           InterpreterError::Kind::InputAbort);
                }
                interpreter->abandon_line();
                print_error({ErrorType::INVALID_ARGUMENT,
                             "printf",
                             "invalid variable name: " + variable,
                             {}});
                return 0;
            }
            print_error(
                {ErrorType::INVALID_ARGUMENT, "printf", "invalid or missing variable name", {}});
            return config::dialect_policy().builtin.multibyte_printf ? 1 : 2;
        }
        if (!readonly_manager_can_assign(base_name, "printf")) {
            return 1;
        }
        format_index = args.size() > 3 && args[3] == "--" ? 4 : 3;
    } else if (args.size() > 1 && args[1] == "--") {
        format_index = 2;
    } else if (args.size() > 1 && args[1].size() > 1 && args[1][0] == '-') {
        print_error({ErrorType::INVALID_ARGUMENT, "printf", "invalid option: " + args[1], {}});
        return 2;
    }
    if (args.size() <= format_index) {
        print_error({ErrorType::INVALID_ARGUMENT, "printf", "missing operand", {}});
        return config::dialect_policy().builtin.multibyte_printf ? 1 : 2;
    }

    if (variable.empty()) {
        return format_output(args, format_index);
    }

    int status = 1;
    std::string value;
    try {
        const ScopedPrintfCapture scoped_capture(value);
        status = format_output(args, format_index);
    } catch (const std::bad_alloc&) {
        // Release the partial value first, because the error report allocates memory.
        value = std::string();
        print_error({ErrorType::RUNTIME_ERROR, "printf", "cannot capture formatted output", {}});
        return 1;
    }
    if (config::dialect_policy().builtin.truncate_printf_nul) {
        value.resize(std::min(value.find('\0'), value.size()));
    }
    if (!cjsh_env::TemporaryEnvAssignmentScope::write_result(shell.get(), variable, value)) {
        print_error(
            {ErrorType::INVALID_ARGUMENT, "printf", variable + ": cannot assign variable", {}});
        return 1;
    }
    return status;
}
