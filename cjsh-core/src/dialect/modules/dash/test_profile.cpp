/*
  test_profile.cpp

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

#include <cstddef>
#include <memory>
#include <string_view>

#include "dash_dialect.h"
#include "dialect_profile.h"
#include "grammar_rules.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_option.h"
#include "syntax_parser.h"
#include "syntax_tree.h"
#include "test_support.h"

std::unique_ptr<Shell> shell;

int main() {
    test_support::Counts counts;
    const auto check = [&](bool condition, const char* message) {
        (void)counts.check(test_support::expect(condition, message));
    };
    const config::DialectProfile base{config::shell_dialect(), "example", "Example",
                                      "Use Example semantics", "example-sh"};
    const auto registered = config::parse_shell_dialect(base.name);
    auto derived = config::dash_profile(base);
    check(derived.id == base.id && derived.grammar.dialect == base.id &&
              std::string_view(derived.name) == "example" &&
              std::string_view(derived.invocation()) == "example-sh",
          "A Dash derivative keeps its selector and alias");
    check(derived.grammar.posix && derived.policy.variables.keep_local_shadow &&
              derived.policy.variables.retain_local_export && derived.builtins && derived.options &&
              derived.jobs && derived.search,
          "A Dash derivative inherits the providers and the local variable rules");
    check(derived.option_default(ShellOption::ExpandAliases) &&
              derived.fixed_options[static_cast<size_t>(ShellOption::ExpandAliases)] &&
              !derived.option_default(ShellOption::Pipefail) &&
              derived.fixed_options[static_cast<size_t>(ShellOption::Pipefail)],
          "A Dash derivative fixes alias expansion and pipefail");
    const auto accepts = [](const syntax::GrammarRules& grammar) {
        try {
            (void)syntax::parse_program("cat <<< word", grammar);
            return true;
        } catch (const syntax::SyntaxError&) {
            return false;
        }
    };
    derived.grammar.here_string = true;
    check(accepts(derived.grammar) && !accepts(config::dash_dialect.grammar),
          "Only the derivative accepts a here string after a grammar change");
    const auto arithmetic = [&](std::string_view expression, bool closed) {
        const auto scan =
            syntax::Parser::scan(expression, syntax::with_runtime_extensions(derived.grammar));
        return scan.regions.size() == 1 && scan.regions[0].kind == syntax::RegionKind::Arithmetic &&
               scan.regions[0].closed == closed;
    };
    check(arithmetic("$((1)", false), "A lone parenthesis leaves an arithmetic expansion open");
    check(arithmetic("$((1;2))", true), "A separator preserves the arithmetic region");
    derived.grammar.backquote_command_list = false;
    const auto& grammar = config::dash_dialect.grammar;
    constexpr std::string_view partial = "if echo `echo ok )`; then\n";
    syntax::CompletenessCheck input;
    check(!input.complete(partial, grammar) && input.complete(partial, derived.grammar) &&
              !input.complete(partial, grammar),
          "Each grammar determines whether a backquote terminator ends the command list");
    try {
        (void)syntax::parse_program("echo `echo ok )`", derived.grammar);
        check(false, "A strict backquote body rejects a stray parenthesis");
    } catch (const syntax::SyntaxError& error) {
        const auto* inner = error.substitution();
        check(inner && inner->source == "echo ok )" && inner->cause.offset() == 8 &&
                  inner->cause.token_size() == 1,
              "A nested syntax error retains its own source and token span");
    }
    check(!base.grammar.posix && !base.grammar.here_string && !base.builtins &&
              !base.option_default(ShellOption::ExpandAliases) &&
              config::parse_shell_dialect(base.name) == registered,
          "A derivative leaves the base and the registry intact");
    counts.report();
    return counts.failed ? 1 : 0;
}
