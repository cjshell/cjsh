/*
  zsh_multios.h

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

#ifndef CJSH_CORE_SRC_DIALECT_MODULES_ZSH_EXECUTION_ZSH_MULTIOS_H
#define CJSH_CORE_SRC_DIALECT_MODULES_ZSH_EXECUTION_ZSH_MULTIOS_H

#include <sys/types.h>

#include <map>
#include <optional>
#include <vector>

#include "dialect_redirections.h"

// Preserve the order of files and pipe endpoints for each Zsh descriptor.
class ZshMultios final : public DialectRedirections {
   public:
    explicit ZshMultios(const Command& command);
    ~ZshMultios() override;
    ZshMultios(const ZshMultios&) = delete;
    ZshMultios& operator=(const ZshMultios&) = delete;

    // Return the descriptor if a redirection mixes input and output.
    std::optional<int> before(const CommandRedirection& redirection) override;
    void connect() override;
    void wait(bool cancel = false) override;
    void supervise_child() override;

   private:
    struct Group {
        bool input;
        std::vector<int> files;
    };
    struct Relay {
        pid_t pid;
        bool input;
    };
    std::optional<int> add(int fd, bool input);
    void connect(int fd, Group& group);

    int first_copy = 0;
    std::map<int, Group> groups;
    std::vector<Relay> relays;
};

#endif  // CJSH_CORE_SRC_DIALECT_MODULES_ZSH_EXECUTION_ZSH_MULTIOS_H
