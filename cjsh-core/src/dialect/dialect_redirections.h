/*
  dialect_redirections.h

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

#ifndef CJSH_CORE_SRC_DIALECT_DIALECT_REDIRECTIONS_H
#define CJSH_CORE_SRC_DIALECT_DIALECT_REDIRECTIONS_H

#include <memory>
#include <optional>

#include "shell.h"
#include "shell_dialect.h"

struct Command;
struct CommandRedirection;

class DialectRedirections {
   public:
    virtual ~DialectRedirections() = default;
    // A provider reports the descriptor when a redirection mixes input and output.
    virtual std::optional<int> before(const CommandRedirection& redirection) = 0;
    virtual void connect() = 0;
    virtual void wait(bool cancel) = 0;
    virtual void supervise_child() = 0;
};

inline bool uses_multiple_redirections() {
    return config::active_profile().redirections && shell &&
           shell->get_shell_option(ShellOption::Multios);
}

inline std::unique_ptr<DialectRedirections> prepare_redirections(const Command& command) {
    return uses_multiple_redirections() ? config::active_profile().redirections(command) : nullptr;
}

#endif  // CJSH_CORE_SRC_DIALECT_DIALECT_REDIRECTIONS_H
