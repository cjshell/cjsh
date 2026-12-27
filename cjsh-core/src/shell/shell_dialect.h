/*
  shell_dialect.h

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

#ifndef CJSH_CORE_SRC_SHELL_SHELL_DIALECT_H
#define CJSH_CORE_SRC_SHELL_SHELL_DIALECT_H

#include <cstdint>
#include <optional>
#include <string_view>

namespace config {

enum class ShellDialect : std::uint8_t {
    Cjsh,
    Posix,
    Bash,
    Dash,
    Ksh93,
    Zsh
};

ShellDialect shell_dialect();
void set_shell_dialect(ShellDialect dialect);
void set_posix_mode(bool enabled);
std::optional<ShellDialect> parse_shell_dialect(std::string_view name);
const char* shell_dialect_name();
constexpr bool uses_posix_grammar(ShellDialect dialect) {
    return dialect == ShellDialect::Posix || dialect == ShellDialect::Dash;
}
constexpr bool supplies_pipestatus(ShellDialect dialect) {
    return dialect == ShellDialect::Cjsh || dialect == ShellDialect::Bash ||
           dialect == ShellDialect::Posix;
}
constexpr bool rejects_local_option(ShellDialect dialect, std::string_view operand) {
    if (dialect == ShellDialect::Dash && operand == "-") {
        return false;
    }
    return uses_posix_grammar(dialect) && !operand.empty() &&
           (operand.front() == '-' || operand.front() == '+');
}
bool is_posix_mode();
bool is_dash_mode();
bool is_ksh_mode();
bool is_zsh_mode();
int syntax_error_status(bool sourced_file = false);
bool is_bash_mode();
bool uses_bash_variables();
inline bool is_zsh_dimension(std::string_view name) {
    return (name == "LINES" || name == "COLUMNS") && is_zsh_mode();
}
inline bool is_readonly_dialect_variable(std::string_view name) {
    return ((name == "UID" || name == "EUID") && !is_posix_mode() && !is_ksh_mode()) ||
           ((name == "GID" || name == "EGID" || name == "ZSH_SUBSHELL") && is_zsh_mode()) ||
           ((name == "SHELLOPTS" || name == "BASHOPTS" || name == "BASH_VERSINFO") &&
            uses_bash_variables()) ||
           (name == "PPID" && is_bash_mode());
}

}  // namespace config

#endif
