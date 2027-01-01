/*
  dash_interactive.cpp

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

#include "dash_dialect.h"

#include <unistd.h>
#include <csignal>
#include <cstddef>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "dialect_jobs.h"
#include "error_out.h"
#include "grammar_rules.h"
#include "interpreter.h"
#include "job_control.h"
#include "pipeline_status_utils.h"
#include "shell.h"
#include "shell_env.h"
#include "syntax_parser.h"
#include "syntax_tree.h"
#include "wait_status_utils.h"

namespace {

std::string job_line(const JobManager& manager, const JobControlJob& job, bool long_format, bool,
                     JobNotice) {
    const char mark = job.job_id == manager.get_current_job()    ? '+'
                      : job.job_id == manager.get_previous_job() ? '-'
                                                                 : ' ';
    const std::string header = "[" + std::to_string(job.job_id) + "] " + mark + " ";
    constexpr size_t command_column = 33;
    const bool stages = !job.has_custom_name() && job.stage_offsets.size() + 1 == job.pids.size();
    const size_t count = stages ? job.pids.size() : 1;
    std::string text;
    for (size_t i = 0; i < count; ++i) {
        if (i == 0 || long_format) {
            const auto start = text.size();
            text += i ? std::string(header.size(), ' ') : header;
            if (long_format) {
                text += std::to_string(job.pids[i]) + " ";
            }
            if (i == 0) {
                if (job.stopped() && job.stop_signal > 0) {
                    text += wait_status_utils::signal_text(job.stop_signal);
                } else {
                    const auto signal = wait_status_utils::signal_message(job.last_status);
                    text += signal.empty() ? JobManager::job_state_text(job) : signal;
                }
            }
            const auto width = text.size() - start;
            text.append(width < command_column ? command_column - width : 1, ' ');
        }
        if (job.process_group) {
            const auto& command = job.display_command();
            const auto begin = i == 0 ? 0 : job.stage_offsets[i - 1];
            const auto end = i + 1 < count ? job.stage_offsets[i] - 3 : command.size();
            text.append(command, begin, end - begin);
        }
        if (i + 1 < count) {
            text += long_format ? " |\n" : " | ";
        }
    }
    return text + "\n";
}

// Dash compares a name with the first stage.
// It keeps no text for a job that starts without job control.
bool match_job(const JobControlJob& job, std::string_view name) {
    std::string_view command;
    if (job.process_group) {
        command = job.display_command();
        if (!job.has_custom_name() && !job.stage_offsets.empty()) {
            command = command.substr(0, job.stage_offsets.front() - 3);
        }
    }
    if (name.front() == '?') {
        return command.find(name.substr(1)) != std::string_view::npos;
    }
    return command.substr(0, name.size()) == name;
}

void report_signal(int status) {
    if (const auto message = wait_status_utils::signal_message(status); !message.empty()) {
        std::cerr << message << '\n';
    }
}

void notify_status(const JobManager& manager, const JobControlJob& job) {
    if (job.background || job.stopped()) {
        std::cerr << job_line(manager, job, false, false, JobNotice::List);
    } else if (job.termination_signal == SIGINT && !config::execute_command &&
               config::interactive_mode && isatty(STDIN_FILENO)) {
        std::cerr << '\n';
    }
}

// The Dash parser can leave an EOF token for the next prompt substitution.
// A backquote then reads an empty command. A dollar substitution still needs ')'.
const syntax::WordPart* first_substitution(const syntax::WordPart::Parts& parts) {
    for (const auto& part : parts) {
        if (part.kind == syntax::WordPartKind::CommandSubstitution ||
            part.kind == syntax::WordPartKind::Backquote) {
            return &part;
        }
        if (const auto* nested = first_substitution(part.parts())) {
            return nested;
        }
    }
    return nullptr;
}

bool apply_prompt_eof(std::string& text) {
    try {
        syntax::Parser parser(text,
                              syntax::with_runtime_extensions(syntax::current_grammar_rules()));
        const auto word = parser.here_document_word();
        if (const auto* part = first_substitution(word.parts)) {
            if (part->kind == syntax::WordPartKind::Backquote) {
                text.erase(part->span.begin, part->span.end - part->span.begin);
            } else {
                const syntax::SyntaxError error("unexpected end of file", part->span.begin, "')'");
                (void)print_dialect_syntax_error(error, text);
                return false;
            }
        }
    } catch (const syntax::SyntaxError& error) {
        (void)print_dialect_syntax_error(error, text);
        return false;
    }
    return true;
}

}  // namespace

constexpr DialectJobs config::dash_jobs = [] {
    DialectJobs jobs{};
    jobs.format = job_line;
    jobs.status = notify_status;
    jobs.command = dash_job_text;
    jobs.terminal_warning = "can't access tty; job control turned off";
    jobs.reuse_numbers = true;
    jobs.inherit_parent_jobs = false;
    jobs.notify_monitored_scripts = true;
    jobs.reset_stop_signals = true;
    jobs.trap_foreground_interrupt = true;
    jobs.negate_in_background = true;
    jobs.report_signal = report_signal;
    jobs.matches = match_job;
    return jobs;
}();

std::string config::expand_dash_env_path(const std::string& path) {
    // ENV uses the expansion rules of an unquoted here-document. A substitution
    // cannot change the status that the first command of the file sees.
    try {
        const pipeline_status_utils::ScopedStatus status;
        return shell->get_interpreter()->expand_substitutions(path);
    } catch (const syntax::SyntaxError& error) {
        (void)print_dialect_syntax_error(error, path);
    } catch (const std::runtime_error& error) {
        print_error({ErrorType::RUNTIME_ERROR, "ENV", error.what(), {}});
    }
    pipeline_status_utils::set_last_status_env(2);
    return {};
}

std::string config::decode_dash_prompt(std::string text, bool interactive) {
    if (secure_mode || !shell || !shell->get_interpreter()) {
        return text;
    }
    if (!interactive && shell->get_interpreter()->consume_input_eof() &&
        (text.find("$(") != text.npos || text.find('`') != text.npos) && !apply_prompt_eof(text)) {
        return text;
    }
    // Substitutions in PS4 see the x flag. Trace output here would recursively expand PS4.
    auto& trace = shell->dialect_state.trace;
    const DialectState::TraceScope suppress(trace, {trace.output, nullptr, true});
    return shell->get_interpreter()->expand_prompt_substitutions(std::move(text), true);
}
