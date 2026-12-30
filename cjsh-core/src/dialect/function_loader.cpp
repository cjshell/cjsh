/*
  function_loader.cpp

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

#include "interpreter.h"

#include <string>
#include <utility>
#include <vector>

#include "error_out.h"
#include "function_evaluator.h"
#include "grammar_rules.h"
#include "parser.h"
#include "syntax_parser.h"
#include "syntax_tree.h"

std::string ShellScriptInterpreter::autoload_flags(const std::string& name) const {
    const auto it = functions.find(name);
    return it == functions.end() ? std::string{} : it->second->autoload_flags;
}

bool ShellScriptInterpreter::register_autoload(const std::string& name, std::string flags,
                                               const std::string& path,
                                               function_evaluator::FunctionLoader loader) {
    if (!has_function(name) && !set_function_body(name, ":")) {
        return false;
    }
    auto& pending = *functions.at(name);
    pending.autoload_flags = std::move(flags);
    pending.loader = loader;
    if (!path.empty()) {
        pending.defined_source = path;
    }
    return true;
}

bool ShellScriptInterpreter::load_function(const std::string& name,
                                           const std::vector<std::string>& parameters) {
    const auto pending = functions.at(name);
    if (!pending->loader) {
        return true;
    }
    auto loaded_source =
        pending->loader(variable_manager, name, pending->defined_source, pending->autoload_flags);
    if (!loaded_source) {
        return false;
    }
    auto& source = loaded_source->text;
    const auto& path = loaded_source->path;
    if (loaded_source->expand_aliases && parser) {
        source = parser->expand_aliases(source);
    }
    // A file with just a definition gives the function directly.
    try {
        const auto tree = syntax::parse_program(source, syntax::current_grammar_rules());
        if (tree.items.size() == 1 && tree.items.front().and_or.pipelines.size() == 1 &&
            tree.items.front().and_or.pipelines.front().commands.size() == 1) {
            const auto& command = tree.items.front().and_or.pipelines.front().commands.front();
            if (command.kind == syntax::CommandKind::Function && command.name == name) {
                if (execute_compound(command, source, 0) != 0) {
                    return false;
                }
                functions.at(name)->defined_source = path;
                return true;
            }
        }
    } catch (const syntax::SyntaxError& error) {
        print_error({ErrorType::INVALID_ARGUMENT, name, error.what(), {}});
        return false;
    }
    if (!set_function_body(name, source)) {
        return false;
    }
    const auto definition = functions.at(name);
    definition->defined_source = path;
    if (loaded_source->initialize) {
        // In this mode, the initializer must define the function before its first call.
        (void)execute_function_call({name, definition}, parameters);
        const auto loaded = functions.find(name);
        if (loaded == functions.end() || loaded->second == definition || autoload_pending(name)) {
            functions[name] = pending;
            print_error(
                {ErrorType::INVALID_ARGUMENT, name, "the file did not define the function", {}});
            return false;
        }
    }
    return true;
}
