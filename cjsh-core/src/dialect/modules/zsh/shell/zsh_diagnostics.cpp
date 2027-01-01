/*
  zsh_diagnostics.cpp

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

#include "dialect/modules/zsh/zsh_dialect.h"

#include <cstddef>
#include <ostream>
#include <string_view>

#include "error_out.h"
#include "prompt.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"

bool config::append_zsh_message(std::ostream& out, const ErrorInfo& error, std::string_view source,
                                size_t line) {
    if (error.type != ErrorType::UNKNOWN_ERROR) {
        return false;
    }
    const auto* frame = shell ? shell->dialect_state.active_frame() : nullptr;
    if (frame) {
        source = frame->name;
        if (frame->context == "shfunc" && line) {
            --line;
        }
    } else if (source.empty() && config::execute_command) {
        source = shell_dialect_name();
    }
    if (source.empty()) {
        line = 0;
        if (error.command_used.empty()) {
            source = shell_dialect_name();
        }
    }
    if (!source.empty()) {
        out << prompt::caret_notation(source, false) << ':';
    }
    if (!error.command_used.empty()) {
        out << prompt::caret_notation(error.command_used, false) << ':';
    }
    if (line) {
        out << line << ':';
    }
    out << ' ' << prompt::caret_notation(error.message, true);
    return true;
}
