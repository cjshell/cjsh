/*
  dynamic_parameters.cpp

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

#include "variable_manager.h"

#include <unistd.h>
#include <chrono>
#include <cstdint>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"

bool VariableManager::is_assignable_dynamic_scalar(std::string_view name) const {
    const auto& profile = config::active_profile();
    const auto* params = profile.parameters;
    return profile.policy.variables.extended_dynamic_vars &&
           (name == "SECONDS" || (name == "RANDOM" && profile.policy.variables.dynamic_random) ||
            (params && params->assignable && params->assignable(name))) &&
           !dynamic_parameter_unset(name) && plain_dynamic_parameters_.count(name) == 0;
}

bool VariableManager::hide_dynamic_parameter(const std::string& name) {
    // FUNCNAME and the other arrays of the call stack keep their values, as in Bash.
    return (is_dynamic_scalar(name) || is_line_number(name) ||
            (name == "DIRSTACK" && is_dynamic_array(name))) &&
           plain_dynamic_parameters_.insert(name).second;
}

// unset removes the special meaning of LINENO, as in Bash and yash.
bool VariableManager::is_line_number(std::string_view name) const {
    return name == "LINENO" && config::dialect_policy().variables.dynamic_lineno &&
           unset_dynamic_scalars_.count(name) == 0 && plain_dynamic_parameters_.count(name) == 0 &&
           !hides_special_parameter(name);
}

void VariableManager::enter_subshell() {
    ++subshell_level_;
    random_state_.reset();
}

std::uint32_t VariableManager::next_random() const {
    if (!random_state_) {
        random_state_ = std::random_device{}();
    }
    // Bash gives a new value on each read. Its seed sets the full sequence.
    std::uint32_t result = last_random_;
    while (result == last_random_) {
        const std::int64_t state = *random_state_ == 0 ? 123459876 : *random_state_;
        std::int64_t next = (16807 * (state % 127773)) - (2836 * (state / 127773));
        next += next < 0 ? 0x7fffffff : 0;
        random_state_ = static_cast<std::uint32_t>(next);
        result = ((*random_state_ >> 16) ^ (*random_state_ & 0xffffU)) & 0x7fffU;
    }
    last_random_ = result;
    return result;
}

bool VariableManager::is_dynamic_scalar(std::string_view name) const {
    const auto& policy = config::dialect_policy();
    if (!policy.variables.extended_dynamic_vars || plain_dynamic_parameters_.count(name) != 0) {
        return false;
    }
    if (is_assignable_dynamic_scalar(name)) {
        // A local variable hides the dynamic value, as in Bash.
        return find_local_frame(std::string(name)) >= local_variable_stack.size();
    }
    if (name == "COMP_WORDBREAKS") {
        return policy.variables.dynamic_comp_wordbreaks &&
               unset_dynamic_scalars_.count(name) == 0 &&
               find_local_frame("COMP_WORDBREAKS") >= local_variable_stack.size() &&
               !has_global_scalar_binding("COMP_WORDBREAKS");
    }
    if (name == "UID" || name == "EUID" ||
        ((name == "GID" || name == "EGID") && policy.variables.group_parameters)) {
        return !hides_special_parameter(name) && !has_global_scalar_binding(std::string(name));
    }
    if (name == "HISTCMD") {
        return !hides_special_parameter(name);
    }
    const auto* params = config::active_profile().parameters;
    return params && params->has_scalar(*this, name);
}

bool VariableManager::is_dynamic_array(std::string_view name) const {
    const auto* params = config::active_profile().parameters;
    return params && params->has_array(*this, name) && plain_dynamic_parameters_.count(name) == 0;
}

const DialectArrayWriter* VariableManager::dynamic_array_writer(std::string_view name) const {
    const auto* params = config::active_profile().parameters;
    if (!params || !params->array_writer) {
        return nullptr;
    }
    const auto* writer = params->array_writer(name);
    return writer && is_dynamic_array(name) ? writer : nullptr;
}

std::optional<std::string> VariableManager::read_dynamic_scalar(std::string_view name) const {
    if (!is_dynamic_scalar(name)) {
        return std::nullopt;
    }
    if (name == "COMP_WORDBREAKS") {
        return std::string(" \t\n\"'><=;|&(:");
    }
    if (name == "UID") {
        return std::to_string(getuid());
    }
    if (name == "EUID") {
        return std::to_string(geteuid());
    }
    if (name == "GID") {
        return std::to_string(getgid());
    }
    if (name == "EGID") {
        return std::to_string(getegid());
    }
    if (name == "SECONDS") {
        const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
                                 std::chrono::steady_clock::now() - seconds_origin_)
                                 .count();
        return std::to_string(seconds_offset_ + elapsed);
    }
    if (name == "RANDOM") {
        return std::to_string(next_random());
    }
    if (name == "HISTCMD") {
        if (config::active_profile().history && shell) {
            return std::to_string(shell->dialect_history().current_number());
        }
        return std::to_string(cjsh_env::command_sequence() + 1);
    }
    return config::active_profile().parameters->read_scalar(*this, name);
}

std::vector<std::string> VariableManager::read_dynamic_array(std::string_view name) const {
    if (!is_dynamic_array(name)) {
        return {};
    }
    return config::active_profile().parameters->read_array(*this, name);
}
