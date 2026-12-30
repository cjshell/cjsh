/*
  function_export.cpp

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

#include "function_export.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <unordered_map>

#include "shell_dialect.h"
#include "shell_env.h"

namespace {

// A later command can change the dialect before it removes or redefines the function.
std::unordered_map<std::string, std::string>& exported_functions() {
    static std::unordered_map<std::string, std::string> names;
    return names;
}

std::string format_exported_function_value(const std::string& definition_text) {
    const size_t parens = definition_text.find("()");
    const std::string_view tail = parens != std::string::npos
                                      ? std::string_view(definition_text).substr(parens + 2)
                                      : std::string_view(definition_text);
    const size_t body_start = tail.find_first_not_of(" \t\r\n");
    if (body_start == std::string_view::npos) {
        return "() { :; }";
    }
    const std::string_view body = tail.substr(body_start);
    if (body.front() == '{') {
        return "() " + std::string(body);
    }
    return "() { " + std::string(body) + "\n}";
}
}  // namespace

config::FunctionExport config::encode_shell_function(const std::string& name,
                                                     const std::string& definition) {
    return {"BASH_FUNC_" + name + "%%", format_exported_function_value(definition)};
}

bool exported_function_manager_set(const std::string& name, const std::string& definition_text) {
    const auto encode = config::active_profile().encode_function;
    if (!encode) {
        exported_function_manager_clear(name);
        return false;
    }
    const auto entry = encode(name, definition_text);
    if (cjsh_env::set_process_env(entry.name.c_str(), entry.value.c_str(), 1) != 0) {
        return false;
    }
    auto& exports = exported_functions();
    const auto previous = exports.find(name);
    if (previous != exports.end() && previous->second != entry.name) {
        (void)cjsh_env::unset_process_env(previous->second);
    }
    exports[name] = entry.name;
    return true;
}

void exported_function_manager_clear(const std::string& name) {
    auto& exports = exported_functions();
    const auto entry = exports.find(name);
    if (entry != exports.end()) {
        (void)cjsh_env::unset_process_env(entry->second);
        exports.erase(entry);
    }
}

bool exported_function_manager_is(const std::string& name) {
    return exported_functions().count(name) != 0;
}
