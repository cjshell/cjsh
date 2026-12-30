/*
  script_dispatch.cpp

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

#include "script_dispatch.h"

#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <fstream>
#include <ios>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "cjsh_filesystem.h"
#include "shell_dialect.h"
#include "shell_env.h"

#if !defined(__GLIBC__) || !defined(_GNU_SOURCE)
extern "C" char** environ;
#endif

namespace script_dispatch {

namespace {

// Bash refuses a file with a NUL byte in its first line, or in its first two lines after "#!".
bool file_is_binary(const std::string& path) {
    char sample[80] = {};
    std::ifstream file(path, std::ios::binary);
    (void)file.read(sample, sizeof(sample));
    int lines = sample[0] == '#' && sample[1] == '!' ? 2 : 1;
    for (std::streamsize i = 0; i < file.gcount() && lines > 0; ++i) {
        if (sample[i] == '\0') {
            return true;
        }
        lines -= sample[i] == '\n' ? 1 : 0;
    }
    return false;
}

std::string resolve_script_path(const std::string& command, const char* cached_path) {
    if (cached_path != nullptr && cached_path[0] != '\0') {
        return std::string(cached_path);
    }
    const bool explicit_path = command.find('/') != std::string::npos;
    if (explicit_path && !config::dialect_policy().execution.explicit_path_errors) {
        return command;
    }
    auto resolved = cjsh_filesystem::resolve_executable_for_execution(command);
    if (explicit_path && resolved.empty()) {
        return command;
    }
    return resolved;
}

// execvp calls execve for each PATH entry, and a failed execve can take
// milliseconds on macOS. Return true only when execvp must fail with ENOENT:
// PATH is set and no PATH entry holds the name.
bool path_has_no_entry_for(const std::string& name) {
    const char* path = std::getenv("PATH");
    if (path == nullptr || name.empty() || name.find('/') != std::string::npos) {
        return false;
    }
    std::string_view rest(path);
    std::string candidate;
    while (true) {
        const size_t colon = rest.find(':');
        // execvp reads an empty PATH entry as the current directory.
        candidate.assign(rest.substr(0, colon));
        if (!candidate.empty()) {
            candidate.push_back('/');
        }
        candidate.append(name);
        struct stat st{};
        // Other errors, such as ENOTDIR or EACCES, can change the errno of execvp.
        if (::stat(candidate.c_str(), &st) == 0 || errno != ENOENT) {
            return false;
        }
        if (colon == std::string_view::npos) {
            return true;
        }
        rest.remove_prefix(colon + 1);
    }
}

}  // namespace

void exec_command_file(const std::vector<std::string>& args, const char* cached_path,
                       const std::string* name) {
    auto c_args = cjsh_env::build_exec_argv(args);
    std::string name_buffer;
    std::vector<char*> environment;
    // Zsh consumes ARGV0. Keep the caller's environment intact if exec fails.
    if (const auto* override_name =
            config::dialect_policy().execution.argv0 ? std::getenv("ARGV0") : nullptr) {
        name_buffer = override_name;
        c_args.front() = name_buffer.data();
        for (char** entry = environ; *entry; ++entry) {
            if (std::string_view(*entry).substr(0, 6) != "ARGV0=") {
                environment.push_back(*entry);
            }
        }
        environment.push_back(nullptr);
    } else if (name != nullptr) {
        name_buffer = *name;
        c_args.front() = name_buffer.data();
    }
    auto script_path = resolve_script_path(args.front(), cached_path);
    const bool own_interpreter = config::dialect_policy().execution.interpret_executable_text;
    if (script_path.empty()) {
        // execvp can invoke the system shell even when the profile selects this interpreter.
        if (own_interpreter || path_has_no_entry_for(args.front())) {
            errno = ENOENT;
        } else {
            (void)execvp(args.front().c_str(), c_args.data());
        }
        return;
    }
    // Use execve because execvp can start /bin/sh for binary files on glibc and macOS.
    (void)execve(script_path.c_str(), c_args.data(),
                 environment.empty() ? environ : environment.data());
    if (errno != ENOEXEC) {
        return;
    }
    if (file_is_binary(script_path)) {
        errno = ENOEXEC;
        return;
    }
    if (own_interpreter) {
        const auto executable = cjsh_filesystem::running_executable_path();
        if (executable.empty()) {
            errno = ENOEXEC;
            return;
        }
        const char* path = std::getenv("PATH");
        if (path && !*path && args.front().find('/') == std::string::npos) {
            script_path = args.front();
        }
        std::vector<std::string> shell_args{executable, "--dialect", config::shell_dialect_name(),
                                            "--", std::move(script_path)};
        shell_args.insert(shell_args.end(), args.begin() + 1, args.end());
        auto argv = cjsh_env::build_exec_argv(shell_args);
        (void)execve(executable.c_str(), argv.data(),
                     environment.empty() ? environ : environment.data());
        return;
    }
    // sh, bash, and zsh read a leading '-' or '+' as an option.
    if (script_path.front() == '-' || script_path.front() == '+') {
        script_path.insert(0, "./");
    }
    std::vector<std::string> shell_args{"sh", std::move(script_path)};
    (void)shell_args.insert(shell_args.end(), args.begin() + 1, args.end());
    auto c_shell_args = cjsh_env::build_exec_argv(shell_args);
    (void)execv("/bin/sh", c_shell_args.data());
    errno = ENOEXEC;
}

}  // namespace script_dispatch
