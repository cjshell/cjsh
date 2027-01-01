/*
  dialect_state.cpp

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

#include "dialect_state.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

#include "error_out.h"
#include "flags.h"
#include "interpreter.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"

void DialectState::set_job_title(std::string_view title) const {
    // Restart and $0 use the original strings. Only the process argument bytes may change.
    const auto& original = flags::startup_args();
    if (!process_argv || original.empty()) {
        return;
    }
    size_t capacity = original.front().size();
    for (size_t i = 1; i < original.size(); ++i) {
        if (process_argv[i - 1] + original[i - 1].size() + 1 != process_argv[i]) {
            break;
        }
        capacity += original[i].size();
#ifndef __APPLE__
        ++capacity;
#endif
    }
#ifdef __APPLE__
    // Darwin reads argc strings. Keep one terminator per argument and a nonempty first string.
    if (title.empty()) {
        title = " ";
    }
#endif
    title = title.substr(0, capacity);
    for (size_t i = 0; i < original.size(); ++i) {
        const size_t bytes = original[i].size() + 1;
        const size_t used = std::min(bytes, title.size());
        std::copy_n(title.begin(), used, process_argv[i]);
        std::fill_n(process_argv[i] + used, bytes - used, '\0');
        title.remove_prefix(used);
    }
}

const DialectState::Frame* DialectState::active_frame() const {
    for (auto it = evaluations().rbegin(); it != evaluations().rend(); ++it) {
        if (!it->name.empty()) {
            return &*it;
        }
    }
    return nullptr;
}

DialectState::Location DialectState::definition_location(std::string_view file, size_t line) const {
    // A nested definition keeps the physical source after the caller returns.
    size_t offset = 0;
    for (auto it = evaluations().rbegin(); it != evaluations().rend(); ++it) {
        if (it->context == "eval") {
            if (!offset) {
                offset = it->source.line;
            }
        } else if (!it->name.empty()) {
            if (!offset && it->context == "shfunc") {
                return {it->source.file, it->source.line + line};
            }
            return {it->source.file, offset + line + 1};
        }
    }
    return {
        file.empty() && config::execute_command ? config::shell_dialect_name() : std::string(file),
        offset + line + 1};
}

DialectEvaluation::DialectEvaluation(std::string_view context, std::string_view name,
                                     std::string_view source, size_t line) {
    if (!config::dialect_policy().execution.evaluation_stack || !shell || context.empty()) {
        return;
    }
    auto& state = shell->dialect_state;
    frames_ = &state.evaluation_stacks[static_cast<size_t>(config::shell_dialect())];
    if (config::uses_job_slots() &&
        (context == "file" || context == "eval" || context == "shfunc")) {
        job.emplace(context == "shfunc", context == "file");
    }
    DialectState::Frame frame{context, std::string(name), {}, {}, {}};
    if (!name.empty()) {
        size_t call_line = ActiveLineScope::current_line();
        if (const auto* parent = state.active_frame()) {
            if (parent->context == "shfunc" && call_line) {
                --call_line;
            }
            frame.caller = {parent->name, call_line};
            const size_t offset =
                parent->context == "eval" && call_line ? call_line - 1 : call_line;
            frame.call_file = {parent->source.file, parent->source.line + offset};
        } else {
            const auto& script = shell->get_interpreter()->get_error_source();
            const auto& caller = context == "file" ? script : cjsh_env::env_vars()["0"];
            frame.caller = {
                context == "file" && caller.empty() ? config::shell_dialect_name() : caller,
                call_line};
            frame.call_file = frame.caller;
        }
        if (context == "eval") {
            frame.source = frame.call_file;
        } else if (context == "file") {
            frame.source.file = frame.name;
        } else {
            frame.source = {std::string(source), line};
        }
    }
    frames_->push_back(std::move(frame));
}

DialectEvaluation::~DialectEvaluation() {
    if (frames_) {
        frames_->pop_back();
    }
}
