/*
  trap_command.h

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

#ifndef CJSH_CORE_SRC_BUILTIN_TRAP_COMMAND_H
#define CJSH_CORE_SRC_BUILTIN_TRAP_COMMAND_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "shell_dialect.h"

class Shell;

namespace function_evaluator {
struct FunctionDefinition;
}

// A Zsh function such as TRAPUSR1 that handles a signal.
struct TrapFunction {
    std::string name;
    std::shared_ptr<function_evaluator::FunctionDefinition> definition;
};

class LocalTrapScope {
   public:
    LocalTrapScope();
    ~LocalTrapScope();
    LocalTrapScope(const LocalTrapScope&) = delete;
    LocalTrapScope& operator=(const LocalTrapScope&) = delete;
    void remember(int signal);
    // Run the EXIT trap of the function. Return the status of the function.
    int execute_exit(int status);

   private:
    struct Change {
        int signal;
        bool local;
        std::optional<std::string> action;
        config::StickyDialectPtr dialect;
        std::optional<TrapFunction> function;
    };
    LocalTrapScope* previous;
    std::vector<Change> changes;
    bool zerr_name;
};

// Without errtrace, a function starts without the ERR trap of its caller. The trap returns with the
// caller, unless the function set another one.
class FunctionErrTrapScope {
   public:
    FunctionErrTrapScope();
    ~FunctionErrTrapScope();
    FunctionErrTrapScope(const FunctionErrTrapScope&) = delete;
    FunctionErrTrapScope& operator=(const FunctionErrTrapScope&) = delete;

   private:
    std::optional<std::string> action_;
    config::StickyDialectPtr dialect_;
    pid_t pid_ = 0;
    pid_t trap_pid_ = 0;
};

void trap_manager_execute_trap(int signal);

bool trap_manager_has_trap(int signal);
bool trap_manager_has_active_exit_trap_for_current_pid();
bool trap_manager_has_active_traps_for_current_pid();
bool trap_manager_has_active_err_trap();
bool trap_manager_has_active_debug_trap();
bool trap_manager_has_active_return_trap();
std::optional<int> trap_manager_active_exit_status();
std::optional<int> trap_manager_active_return_status(size_t current_func_depth,
                                                     size_t current_source_depth);

void trap_manager_initialize();
enum class TrapSubshell : std::uint8_t {
    Group,
    Pipeline,
    Substitution
};
void trap_manager_enter_subshell(TrapSubshell context = TrapSubshell::Group);

void trap_manager_set_shell(Shell* shell);

void trap_manager_execute_exit_trap();
// True while a trap action runs.
bool trap_manager_action_running();
bool trap_manager_in_exit_trap();
int trap_manager_execute_debug_trap();
bool trap_manager_execute_err_trap(int status);
void trap_manager_execute_return_trap(int status, bool from_source = false,
                                      size_t finished_func_depth = 0);

struct ScopedDebugTrapSuppression {
    bool previous = false;
    ScopedDebugTrapSuppression();
    ~ScopedDebugTrapSuppression();
    ScopedDebugTrapSuppression(const ScopedDebugTrapSuppression&) = delete;
    ScopedDebugTrapSuppression& operator=(const ScopedDebugTrapSuppression&) = delete;
};

enum class TrapListing : std::uint8_t {
    Inherited,
    Active
};
std::vector<std::pair<int, std::string>> trap_manager_list_traps(
    TrapListing listing = TrapListing::Inherited);
void trap_manager_update(int signal, const std::string& action);
// Connect the definition and removal of a Zsh trap function to the trap table.
void trap_manager_function_defined(
    const std::string& name,
    const std::shared_ptr<function_evaluator::FunctionDefinition>& definition);
void trap_manager_function_removed(const std::string& name);
// True once after a trap function used "return" with a nonzero status.
bool trap_manager_consume_interrupt();
int trap_command(const std::vector<std::string>& args);

#endif  // CJSH_CORE_SRC_BUILTIN_TRAP_COMMAND_H
