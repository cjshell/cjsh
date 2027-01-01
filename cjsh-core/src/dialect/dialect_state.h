/*
  dialect_state.h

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

#ifndef CJSH_CORE_SRC_DIALECT_DIALECT_STATE_H
#define CJSH_CORE_SRC_DIALECT_DIALECT_STATE_H

#include <sys/types.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "shell_dialect.h"

struct DialectEmulation {
    std::string_view name;
    bool reset = false;
    std::vector<std::pair<ShellOption, bool>> overrides;
};

namespace cjsh_filesystem {
class PrivateFd;
}
class LocalTrapScope;

struct DialectState {
    config::DialectOptionState options;
    LocalTrapScope* trap_scope = nullptr;
    bool explicit_exit = false;
    char* const* process_argv = nullptr;
    void set_job_title(std::string_view title) const;

    struct TerminalSize {
        int rows = -1;
        int columns = -1;
        int default_rows = 24;
        int default_columns = 80;

        int dimension(const std::string& name) const {
            if (rows < 0) {
                return 0;
            }
            if (name == "LINES") {
                return rows > 0 ? rows : default_rows;
            }
            return columns > 0 ? columns : default_columns;
        }
    } terminal;

    std::unordered_set<int> foreground_jobs;
    std::vector<std::pair<pid_t, int>> background_reports;
    bool update_job_marks = true;
    std::optional<std::uint64_t> jobs_checked_at;

    // Simple commands trace to the caller's descriptor. Functions use their own stderr.
    struct Trace {
        const cjsh_filesystem::PrivateFd* output = nullptr;
        const std::string* assignment = nullptr;
        bool suppressed = false;
    } trace;
    class TraceScope {
       public:
        TraceScope(Trace& active, Trace next)
            : current(active), saved(std::exchange(active, next)) {
        }
        ~TraceScope() {
            current = saved;
        }
        TraceScope(const TraceScope&) = delete;
        TraceScope& operator=(const TraceScope&) = delete;

       private:
        Trace& current;
        Trace saved;
    };
    using AliasMap = std::unordered_map<std::string, std::string>;
    std::vector<std::string> alias_order;
    AliasMap global_aliases;
    AliasMap suffix_aliases;
    const AliasMap::value_type* suffix_alias(const std::string& name) const;
    std::string substitution_pattern;
    std::string substitution_replacement;
    struct Location {
        std::string file;
        size_t line = 0;

        std::string text() const {
            return file + ":" + std::to_string(line);
        }
    };
    struct Frame {
        std::string_view context;
        std::string name;
        Location caller;
        Location call_file;
        Location source;
    };
    using Evaluations = std::vector<Frame>;
    std::array<Evaluations, config::dialects.size()> evaluation_stacks;
    const Evaluations& evaluations() const {
        return evaluation_stacks[static_cast<size_t>(config::shell_dialect())];
    }

    const Frame* active_frame() const;
    Location definition_location(std::string_view file, size_t line) const;
};

// A shell command can occupy a job number without appearing in the jobs listing.
class JobSlotScope {
   public:
    explicit JobSlotScope(bool reuse, bool source = false);
    ~JobSlotScope();
    JobSlotScope(const JobSlotScope&) = delete;
    JobSlotScope& operator=(const JobSlotScope&) = delete;

   private:
    DialectState* owner = nullptr;
    int slot = 0;
    bool update_marks = false;
};

class DialectEvaluation {
   public:
    explicit DialectEvaluation(std::string_view context, std::string_view name = {},
                               std::string_view source = {}, size_t line = 0);
    ~DialectEvaluation();
    DialectEvaluation(const DialectEvaluation&) = delete;
    DialectEvaluation& operator=(const DialectEvaluation&) = delete;

   private:
    DialectState::Evaluations* frames_ = nullptr;
    std::optional<JobSlotScope> job;
};

#endif  // CJSH_CORE_SRC_DIALECT_DIALECT_STATE_H
