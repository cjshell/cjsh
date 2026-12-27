/*
  interpreter_error.h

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

#ifndef CJSH_CORE_SRC_INTERPRETER_INTERPRETER_ERROR_H
#define CJSH_CORE_SRC_INTERPRETER_INTERPRETER_ERROR_H

#include <cstdint>
#include <stdexcept>
#include <string>

// Carries the failure category and optional signal exit status for interpreter exceptions.
class InterpreterError : public std::runtime_error {
   public:
    enum class Kind : std::uint8_t {
        Runtime,
        Nounset,
        Parameter,
        InputAbort,
        Nesting,
        Command,
        ListAbort,
        ShellExit,
        GlobNoMatch,
        Arithmetic,
        SignalExit
    };

    explicit InterpreterError(const std::string& message, Kind kind = Kind::Runtime)
        : std::runtime_error(message), kind(kind) {
    }

    explicit InterpreterError(int status)
        : std::runtime_error(""), kind(Kind::SignalExit), signal_status(status) {
    }

    Kind kind;
    int signal_status = 0;
};

#endif  // CJSH_CORE_SRC_INTERPRETER_INTERPRETER_ERROR_H
