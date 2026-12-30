/*
  dialect_registry.h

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

#ifndef CJSH_CORE_SRC_DIALECT_DIALECT_REGISTRY_H
#define CJSH_CORE_SRC_DIALECT_DIALECT_REGISTRY_H

#include <array>
#include <cstddef>
#include <string_view>

#include "dialect.h"
#include "dialect_headers.inc"
#include "dialect_profile.h"

namespace config {

constexpr const DialectProfile& module_profile(const DialectProfile& profile,
                                               std::string_view name) {
    if (!profile.name || name != profile.name) {
        throw "Use the dialect directory name as the primary selector.";
    }
    return profile;
}

inline constexpr std::array dialects = {
#include "dialect_profiles.inc"
};

static_assert(dialects.size() == static_cast<size_t>(ShellDialect::Count));
static_assert(
    [] {
        for (size_t i = 0; i < dialects.size(); ++i) {
            const auto& profile = dialects[i];
            if (static_cast<size_t>(profile.id) != i || profile.grammar.dialect != profile.id ||
                !profile.name || !profile.label || !*profile.label || !profile.description ||
                !*profile.description ||
                (profile.alias && std::string_view(profile.name) == profile.alias)) {
                return false;
            }
            for (const auto* name : {profile.name, profile.alias}) {
                if (name == nullptr) {
                    continue;
                }
                const std::string_view key(name);
                if (key.empty() || key.front() == '-' ||
                    key.find_first_of(" \t\r\n|") != std::string_view::npos || key == "status" ||
                    key == "help" || key == "functions" || key == "eval" || key == "source" ||
                    key == "run") {
                    return false;
                }
                for (size_t j = 0; j < i; ++j) {
                    if (key == dialects[j].name || key == dialects[j].invocation()) {
                        return false;
                    }
                }
            }
        }
        return true;
    }(),
    "Register each dialect in enum order with unique names and aliases.");

constexpr const DialectProfile& dialect_profile(ShellDialect dialect) {
    const auto index = static_cast<size_t>(dialect);
    return index < dialects.size() ? dialects[index] : dialects.front();
}

}  // namespace config

#endif  // CJSH_CORE_SRC_DIALECT_DIALECT_REGISTRY_H
