/*
  bash_prompt.cpp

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

#include <optional>
#include <string>

#include "interpreter.h"
#include "parser_utils.h"
#include "pipeline_status_utils.h"
#include "shell.h"
#include "shell_env.h"

namespace config {

std::optional<std::string> bash_prompt_callback(const std::string& text) {
    // Only accept a complete function call. Never parse a rendered path as shell code.
    if (!config::secure_mode && shell && shell->get_shell_option(ShellOption::Promptvars) &&
        text.size() > 3 && text.compare(0, 2, "$(") == 0 && text.back() == ')') {
        const auto name = text.substr(2, text.size() - 3);
        auto* interpreter = shell->get_interpreter();
        if (is_valid_identifier(name) && interpreter && interpreter->has_function(name)) {
            const pipeline_status_utils::ScopedStatus saved_status;
            return interpreter->expand_substitutions(text);
        }
    }
    return std::nullopt;
}

}  // namespace config
