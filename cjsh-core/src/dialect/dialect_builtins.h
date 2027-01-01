/*
  dialect_builtins.h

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

#ifndef CJSH_CORE_SRC_DIALECT_DIALECT_BUILTINS_H
#define CJSH_CORE_SRC_DIALECT_DIALECT_BUILTINS_H

#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "dialect.h"

class Built_ins;

constexpr unsigned kFlagNone = 0;
constexpr unsigned kFlagPosixSpecial = 1U << 0U;
constexpr unsigned kFlagPosixRestricted = 1U << 1U;
constexpr unsigned kFlagFirstBoot = 1U << 2U;
constexpr unsigned kFlagCjshopt = 1U << 3U;
constexpr unsigned kFlagNoSpecialAbort = 1U << 4U;
constexpr unsigned kFlagPosixCustomReject = 1U << 5U;
// Only the original handlers can use the shortcuts in the executor.
constexpr unsigned kFlagFastStandalone = 1U << 6U;
constexpr unsigned kFlagLeaf = 1U << 7U;
constexpr unsigned kFlagCommandPrefix = 1U << 8U;
constexpr unsigned kFlagExec = 1U << 9U;
constexpr unsigned kFlagTrap = 1U << 10U;
constexpr unsigned kFlagBuiltinPrefix = 1U << 11U;
constexpr unsigned kFlagDeclaration = 1U << 12U;
constexpr unsigned kFlagAlias = 1U << 13U;
constexpr unsigned kFlagTextAssignment = 1U << 14U;
constexpr unsigned kFlagUnset = 1U << 15U;

bool builtin_has_flag(std::string_view name, unsigned flag);

using BuiltinHandler = int (*)(Built_ins&, const std::vector<std::string>&);

struct BuiltinEntry {
    std::string_view name;
    // A null handler hides a shared name and leaves external commands available.
    BuiltinHandler handler;
    unsigned flags = kFlagNone;
    config::DialectFeature feature = config::DialectFeature::Shared;
    bool (*enabled)() = nullptr;

    bool available() const;
};

// The table borrows a sorted array with static storage.
class BuiltinTable {
   public:
    template <size_t N>
    constexpr explicit BuiltinTable(const std::array<BuiltinEntry, N>& entries)
        : first(entries.data()), last(entries.data() + N) {
        for (size_t i = 0; i < N; ++i) {
            if (entries[i].name.empty() || (i && entries[i - 1].name >= entries[i].name)) {
                throw "Use unique builtin names in lexical order.";
            }
        }
    }

    const BuiltinEntry* find(std::string_view name) const;
    constexpr const BuiltinEntry* begin() const {
        return first;
    }
    constexpr const BuiltinEntry* end() const {
        return last;
    }

   private:
    const BuiltinEntry* first;
    const BuiltinEntry* last;
};

#endif  // CJSH_CORE_SRC_DIALECT_DIALECT_BUILTINS_H
