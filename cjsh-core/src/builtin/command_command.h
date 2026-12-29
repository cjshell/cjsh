/*
  command_command.h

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

#ifndef CJSH_CORE_SRC_BUILTIN_COMMAND_COMMAND_H
#define CJSH_CORE_SRC_BUILTIN_COMMAND_COMMAND_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

class Shell;

// A bare builtin keeps assignments. A bare command needs a redirection to keep them.
enum class ZshPrefixScope : std::uint8_t {
    Empty,
    Assignment,
    MissingBuiltin,
    Shell,
    Command
};

constexpr bool zsh_prefix_failure_is_local(ZshPrefixScope scope) {
    return scope == ZshPrefixScope::Command || scope == ZshPrefixScope::MissingBuiltin;
}

ZshPrefixScope zsh_prefix_scope(Shell& owner, const std::vector<std::string>& args,
                                size_t first = 0, size_t* program = nullptr);

int command_command(const std::vector<std::string>& args, Shell* shell);

#endif  // CJSH_CORE_SRC_BUILTIN_COMMAND_COMMAND_H
