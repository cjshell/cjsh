/*
  dialect_options.h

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

#ifndef CJSH_CORE_SRC_DIALECT_DIALECT_OPTIONS_H
#define CJSH_CORE_SRC_DIALECT_DIALECT_OPTIONS_H

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

#include "shell_dialect.h"
#include "shell_option.h"

struct ShellOptionDescriptor {
    ShellOption option;
    char short_flag;
    const char* name;
    bool shopt = false;
    config::DialectFeature feature = config::DialectFeature::Shared;

    bool available() const {
        return config::supports(feature);
    }
};

const std::array<ShellOptionDescriptor, static_cast<size_t>(ShellOption::Count)>&
get_shell_option_descriptors();
std::optional<ShellOption> parse_shell_option(const std::string& name);
std::optional<ShellOption> parse_shopt_option(const std::string& name);
std::optional<ShellOption> parse_shell_option_short(char short_flag);

namespace flags {
struct ParseResult;
}

class Shell;
struct DialectEmulation;

struct DialectOption {
    std::string_view name;
    ShellOption option;
    char flag = 0;
    bool default_on = false;
    bool inverted = false;
    bool flag_inverted = false;
    ShellOption excludes = ShellOption::Count;

    // ShellOption::Count selects storage private to the current dialect.
    void set(Shell&, bool enable) const;
    bool enabled(const Shell&, bool fallback = false) const;
};

struct DialectOptions {
    const DialectOption* first;
    const DialectOption* last;
    std::optional<DialectOption> (*by_name)(const std::string&);
    std::optional<DialectOption> (*by_flag)(char);
    std::string (*flags)(const Shell&);
    void (*print)(const Shell&, bool);
    void (*apply)(Shell&, const DialectEmulation&);
    // An exclusive map controls all names and flags, including host extensions.
    bool exclusive = false;
    bool separate_arguments = false;
    bool apply_in_order = false;
    void (*startup_query)(const flags::ParseResult&, bool) = nullptr;

    const DialectOption* begin() const {
        return first;
    }
    const DialectOption* end() const {
        return last;
    }
};

#endif  // CJSH_CORE_SRC_DIALECT_DIALECT_OPTIONS_H
