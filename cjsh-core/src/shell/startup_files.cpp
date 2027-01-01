/*
  startup_files.cpp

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

#include "cjsh_filesystem.h"

#include <sys/stat.h>
#include <unistd.h>

#include <exception>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>

#include "error_out.h"
#include "parser.h"
#include "pipeline_status_utils.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "signal_handler.h"

namespace cjsh_filesystem {

namespace {
bool path_is_regular_file(const std::filesystem::path& path) {
    std::error_code ec;
    return std::filesystem::is_regular_file(path, ec) && !ec;
}

bool write_configuration_file(const std::filesystem::path& target_path,
                              const std::string& content) {
    if (!target_path.parent_path().empty()) {
        std::error_code dir_error;
        (void)std::filesystem::create_directories(target_path.parent_path(), dir_error);
        if (dir_error) {
            print_error({ErrorType::RUNTIME_ERROR,
                         target_path.parent_path().string(),
                         "Failed to prepare configuration directory: " + dir_error.message(),
                         {"Check file permissions"}});
            return false;
        }
    }

    auto write_result = write_file_content(target_path.string(), content);

    if (!write_result.is_ok()) {
        print_error(
            {ErrorType::RUNTIME_ERROR, "", write_result.error(), {"Check file permissions"}});
        return false;
    }

    return true;
}

// return whether a file was loaded and submitted, not whether its commands
// succeeded. optional mode suppresses read diagnostics; missing candidates are
// skipped in either mode, and interruption prevents execution.
bool execute_startup_file_if_present(const std::filesystem::path& path, bool optional_mode,
                                     bool require_regular_file = true) {
    if (SignalHandler::startup_interrupted()) {
        return false;
    }
    if (require_regular_file) {
        if (!path_is_regular_file(path)) {
            return false;
        }
    } else {
        struct stat st{};
        if (stat(path.c_str(), &st) != 0 || S_ISDIR(st.st_mode)) {
            return false;
        }
    }

    // validate and read the same descriptor. a FIFO swapped in after the path
    // check must not block startup, and regular-file symlinks remain supported.
    ScriptInput input;
    auto content = input.prepare(path.string(), require_regular_file);
    if (content.is_error()) {
        if (!optional_mode && !SignalHandler::input_must_stop()) {
            print_error({ErrorType::RUNTIME_ERROR, "source", content.error(), {}});
        }
        return false;
    }
    if (SignalHandler::startup_interrupted()) {
        return false;
    }
    // capture the diagnostic path before sourced commands can change cwd. the
    // shell's source-content entry point supplies nested source and return context.
    std::error_code ec;
    auto source_path = std::filesystem::absolute(path, ec);
    if (ec) {
        source_path = path;
    }
    const int status = shell->execute_script_content(
        content.value(), source_path.lexically_normal().string(), {}, &input);
    if (input.streaming()) {
        pipeline_status_utils::set_last_status_env(status);
    }
    return true;
}

// source at most one candidate. a command failure in a loaded primary is not a
// reason to source the alternate; only failure to load/submit reaches the fallback.
bool process_startup_file_with_fallback(const std::filesystem::path& primary,
                                        const std::filesystem::path& alternate,
                                        bool optional_mode) {
    return execute_startup_file_if_present(primary, optional_mode) ||
           execute_startup_file_if_present(alternate, optional_mode);
}

bool create_default_startup_file(const std::filesystem::path& target_path,
                                 std::string_view file_label, std::string_view load_description) {
    std::string content;
    content.reserve(128 + file_label.size() + load_description.size());
    (void)content.append("#!/usr/bin/env cjsh\n");
    (void)content.append("# cjsh ");
    (void)content.append(file_label);
    (void)content.append("\n# ");
    (void)content.append(load_description);
    content.push_back('\n');

    return write_configuration_file(target_path, content);
}

// apply the shared execution gate at each startup stage. -n must avoid executing
// configuration too, and an interrupted startup must not resume at a later file.
bool startup_files_disabled() {
    return config::secure_mode || config::no_config || config::no_exec ||
           (!config::is_posix_mode() && g_user_home_path().empty()) ||
           SignalHandler::startup_interrupted();
}
}  // namespace

bool create_profile_file(const std::filesystem::path& target_path) {
    return create_default_startup_file(target_path, "Configuration File",
                                       "this file is sourced when the shell starts in login mode");
}

bool create_env_file(const std::filesystem::path& target_path) {
    return create_default_startup_file(
        target_path, "Environment File",
        "this file is sourced for every shell start before login/interactive setup");
}

bool create_source_file(const std::filesystem::path& target_path) {
    return create_default_startup_file(
        target_path, "Source File",
        "this file is sourced when the shell starts in interactive mode");
}

bool create_logout_file(const std::filesystem::path& target_path) {
    return create_default_startup_file(
        target_path, "Logout File",
        "this file is sourced when the shell exits from a login session");
}

bool is_first_boot() {
    return config::cache_persistence_enabled && !file_exists(g_cjsh_first_boot_path());
}

// the caller selects login invocations. POSIX profiles run system then user code;
// native mode uses one primary-or-alternate profile instead of both locations.
void process_profile_files() {
    if (startup_files_disabled()) {
        return;
    }

    if (config::is_posix_mode()) {
        (void)execute_startup_file_if_present("/etc/profile", true);
        if (!cjsh_env::exit_requested() && !g_user_home_path().empty()) {
            (void)execute_startup_file_if_present(g_user_home_path() / ".profile", true);
        }
        return;
    }
    (void)process_startup_file_with_fallback(g_cjsh_profile_path(), g_cjsh_profile_alt_path(),
                                             true);
}

// native environment files precede login and interactive configuration. a nonempty
// CJSH_ENV selects only that file, even if it cannot be loaded; an empty override
// leaves the ordinary primary-or-alternate search in place.
void process_env_files() {
    if (startup_files_disabled() || config::is_posix_mode()) {
        return;
    }

    if (cjsh_env::shell_variable_is_set("CJSH_ENV")) {
        std::string env_override = cjsh_env::get_shell_variable_value("CJSH_ENV");
        if (!env_override.empty()) {
            std::filesystem::path override_path = normalize_override_path(env_override);

            (void)execute_startup_file_if_present(override_path, true);
            return;
        }
    }

    (void)process_startup_file_with_fallback(g_cjsh_env_path(), g_cjsh_env_alt_path(), true);
}

// interactive POSIX startup uses ENV after any login profiles. keep the identity
// check here too so this entry point never loads ENV under mismatched privileges.
void process_posix_env_file() {
    if (!config::is_posix_mode() || !config::interactive_mode || startup_files_disabled() ||
        getuid() != geteuid() || getgid() != getegid()) {
        return;
    }
    std::string path = cjsh_env::get_shell_variable_value("ENV");
    if (path.empty()) {
        return;
    }
    // Treat ENV as one path. The default profile expands only parameters.
    if (const auto expand = config::active_profile().expand_env_path) {
        path = expand(path);
    } else {
        try {
            shell->get_parser()->expand_env_vars(path);
        } catch (const std::exception& error) {
            print_error({ErrorType::RUNTIME_ERROR, "ENV", error.what(), {}});
            return;
        }
    }
    const std::filesystem::path startup_path(path);
    if (!startup_path.empty() && !cjsh_env::exit_requested() &&
        (startup_path.is_absolute() || !g_user_home_path().empty())) {
        (void)execute_startup_file_if_present(startup_path, true, false);
    }
}

// the shell's exit sequence selects login sessions and runs this after exit hooks.
// retain the native configuration gates rather than sourcing a logout file in POSIX mode.
void process_logout_file() {
    if (startup_files_disabled() || config::is_posix_mode()) {
        return;
    }

    (void)process_startup_file_with_fallback(g_cjsh_logout_path(), g_cjsh_logout_alt_path(), true);
}

// the caller selects interactive startup, including -i with a command or script.
// --no-source suppresses this native rc stage without disabling all startup files.
void process_source_files() {
    if (!config::source_enabled || startup_files_disabled() || config::is_posix_mode()) {
        return;
    }

    (void)process_startup_file_with_fallback(g_cjsh_source_path(), g_cjsh_source_alt_path(), false);
}

}  // namespace cjsh_filesystem
