/*
  dash_alias.cpp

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

#include "dash_builtins.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <iostream>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "builtin.h"
#include "builtin_option_parser.h"
#include "shell.h"

namespace {

void forget_removed_aliases(Shell& owner) {
    const auto& aliases = owner.get_aliases();
    auto& order = owner.dialect_state.alias_order;
    order.erase(std::remove_if(order.begin(), order.end(),
                               [&](const auto& name) { return aliases.count(name) == 0; }),
                order.end());
}

void sync_alias_order(Shell& owner) {
    // Other dialects can change the same table without recording the definition order.
    forget_removed_aliases(owner);
    const auto& aliases = owner.get_aliases();
    auto& order = owner.dialect_state.alias_order;
    if (order.size() == aliases.size()) {
        return;
    }
    std::set<std::string_view> added;
    for (const auto& entry : aliases) {
        added.insert(entry.first);
    }
    for (const auto& name : order) {
        added.erase(name);
    }
    for (const auto& name : added) {
        order.emplace_back(name);
    }
}

void print_alias(const std::string& name, const std::string& value) {
    std::cout << name << '=' << dash_quote(value) << '\n';
}

void list_aliases(Shell& owner) {
    // Dash visits 39 buckets and preserves definition order within each bucket.
    std::array<std::vector<const std::string*>, 39> buckets;
    for (const auto& name : owner.dialect_state.alias_order) {
        buckets[dash_name_hash(name) % buckets.size()].push_back(&name);
    }
    const auto& aliases = owner.get_aliases();
    for (const auto& bucket : buckets) {
        for (const auto* name : bucket) {
            print_alias(*name, aliases.at(*name));
        }
    }
}

}  // namespace

int dash_alias(Built_ins& state, const std::vector<std::string>& args) {
    auto& owner = *state.owner_shell();
    sync_alias_order(owner);
    if (args.size() == 1) {
        list_aliases(owner);
        return 0;
    }

    auto& aliases = owner.get_aliases();
    int status = 0;
    for (size_t i = 1; i < args.size(); ++i) {
        const auto& operand = args[i];
        // The first byte belongs to the name even when it is '='.
        const size_t equals = operand.find('=', 1);
        if (equals != std::string::npos) {
            const auto result =
                aliases.insert_or_assign(operand.substr(0, equals), operand.substr(equals + 1));
            if (result.second) {
                owner.dialect_state.alias_order.push_back(result.first->first);
            }
        } else if (const auto found = aliases.find(operand); found != aliases.end()) {
            print_alias(operand, found->second);
        } else {
            std::cerr << "alias: " << operand << " not found\n";
            status = 1;
        }
    }
    return status;
}

int dash_unalias(Built_ins& state, const std::vector<std::string>& args) {
    auto& owner = *state.owner_shell();
    auto& aliases = owner.get_aliases();
    // Dash stops at -a even when more options follow in the same word.
    if (args.size() > 1 && args[1].rfind("-a", 0) == 0) {
        aliases.clear();
        owner.dialect_state.alias_order.clear();
        return 0;
    }
    size_t first = 1;
    if (!builtin_parse_short_options(args, first, "unalias", [](char) { return false; })) {
        return 2;
    }
    int status = 0;
    for (size_t i = first; i < args.size(); ++i) {
        if (aliases.erase(args[i]) == 0) {
            std::cerr << "unalias: " << args[i] << " not found\n";
            status = 1;
        }
    }
    forget_removed_aliases(owner);
    return status;
}
