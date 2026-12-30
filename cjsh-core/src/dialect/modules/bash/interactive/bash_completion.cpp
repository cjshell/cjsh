/*
  bash_completion.cpp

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

#include "dialect/modules/bash/bash_dialect.h"

#include <cstddef>
#include <string>
#include <vector>

#include "completion_tracker.h"
#include "completion_utils.h"
#include "isocline.h"
#include "programmable_completion.h"
#include "shell.h"
#include "shell_env.h"

// Complete the host name after the last @ in the word.
void config::complete_bash_host(ic_completion_env_t* cenv, const std::string& prefix) {
    if (!shell || !shell->get_shell_option(ShellOption::Hostcomplete)) {
        return;
    }
    const size_t space = completion_utils::find_last_unquoted_space(prefix);
    const size_t at = prefix.rfind('@');
    if (at == std::string::npos || (space != std::string::npos && at < space) ||
        prefix.find('/', at) != std::string::npos) {
        return;
    }
    const std::string word = prefix.substr(at + 1);
    std::vector<std::string> hosts;
    collect_host_completions(word, hosts);
    for (const auto& host : hosts) {
        if (ic_stop_completing(cenv) ||
            !completion_tracker::safe_add_completion_prim_with_source(
                cenv, host.c_str(), nullptr, nullptr, "host", static_cast<long>(word.size()), 0)) {
            return;
        }
    }
}
