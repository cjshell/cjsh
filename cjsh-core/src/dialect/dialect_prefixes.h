/*
  dialect_prefixes.h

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

#ifndef CJSH_CORE_SRC_DIALECT_DIALECT_PREFIXES_H
#define CJSH_CORE_SRC_DIALECT_DIALECT_PREFIXES_H

#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <vector>

#include "shell_dialect.h"

class Shell;

// A bare builtin keeps assignments. A bare command needs a redirection to keep them.
enum class PrefixScope : std::uint8_t {
    Empty,
    Assignment,
    MissingBuiltin,
    Shell,
    Command
};

struct DialectPrefixes {
    size_t (*command_options)(const std::vector<std::string>&, size_t first, std::set<char>& flags);
    PrefixScope (*scope)(Shell&, const std::vector<std::string>&, size_t first, size_t* program);
};

inline bool prefix_failure_is_local(Shell& owner, const std::vector<std::string>& args,
                                    size_t first) {
    const auto* prefixes = config::active_profile().prefixes;
    if (!prefixes) {
        return false;
    }
    const auto scope = prefixes->scope(owner, args, first, nullptr);
    return scope == PrefixScope::Command || scope == PrefixScope::MissingBuiltin;
}

#endif  // CJSH_CORE_SRC_DIALECT_DIALECT_PREFIXES_H
