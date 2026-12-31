/*
  dialect_jobs.h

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

#ifndef CJSH_CORE_SRC_DIALECT_DIALECT_JOBS_H
#define CJSH_CORE_SRC_DIALECT_DIALECT_JOBS_H

#include <cstdint>
#include <string>
#include <string_view>

namespace syntax {
struct Command;
}  // namespace syntax

class JobManager;
struct JobControlJob;

enum class JobNotice : std::uint8_t {
    List,
    Foreground,
    Resume
};

struct DialectJobs {
    std::string (*format)(const JobManager&, const JobControlJob&, bool long_format, bool group_id,
                          JobNotice notice);
    void (*write)(const std::string& text);
    void (*started)(const JobControlJob&);
    void (*status)(const JobManager&, const JobControlJob&);
    bool use_slots = false;
    const char* terminal_warning = nullptr;
    bool reuse_numbers = false;
    bool inherit_parent_jobs = true;
    bool notify_monitored_scripts = false;
    bool reset_stop_signals = false;
    bool trap_foreground_interrupt = false;
    bool negate_in_background = false;
    std::string (*command)(const syntax::Command&, std::string_view) = nullptr;
    void (*report_signal)(int wait_status) = nullptr;
    // Compares a job with a name. The name omits the leading percent sign.
    bool (*matches)(const JobControlJob&, std::string_view name) = nullptr;
};

#endif  // CJSH_CORE_SRC_DIALECT_DIALECT_JOBS_H
