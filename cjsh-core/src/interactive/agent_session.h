/*
  agent_session.h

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

#ifndef CJSH_CORE_SRC_INTERACTIVE_AGENT_SESSION_H
#define CJSH_CORE_SRC_INTERACTIVE_AGENT_SESSION_H

#include <sys/types.h>
#include <chrono>
#include <string>
#include <vector>

namespace agent_session {
struct Config {
    std::string name;
    std::string protocol;
    bool steering{false};
    std::string model;
    std::string resume_id;
    std::vector<std::string> command;
    std::string prefix;
    std::string review_key;
};

struct Display {
    // The name is empty if only one session runs.
    std::string name;
    std::chrono::steady_clock::time_point started;
    std::string action;
    std::string detail;
    std::string stats;
    std::string compact_stats;
    // The text that ends an idle session, such as "@@ /quit to leave".
    std::string leave;
    // Ctrl+C on an empty prompt interrupts this session.
    bool interruptible{false};
};

// Send a message or run its slash command. Return false to keep the input for the user.
bool submit(Config& options, const std::string& query, const std::string& entry);
// Load a saved session, or list the saved sessions if the ID is empty. Return an error message.
std::string resume(Config& options, const std::string& id);
void drain();
std::vector<Display> displays();

// Answer the most urgent request of these sessions.
void review(const std::vector<std::string>& names);

// An empty name selects all sessions.
bool interrupt(const std::string& name = {});
void stop(const std::string& name = {});
bool running(const std::string& name = {});

// Interrupt the busy session that the user used last.
bool interrupt_recent();
// Return the running session that the user used last, or an empty name.
std::string recent(const std::vector<std::string>& names);
std::string status(const std::string& name);

struct Completion {
    std::string text;
    std::string description;
};

// List the words that can follow a slash, or the skills that can follow a dollar sign.
std::vector<Completion> command_names(const Config& options);
std::vector<Completion> skill_names(const Config& options);
// List the values of a command, such as the models for `/model`.
std::vector<Completion> command_values(const Config& options, const std::string& name);
// Report whether the user can run this command now. cjsh cannot know the commands of a server
// that does not run.
bool known_command(const Config& options, const std::string& name);

// Start the server without a message if it does not run. Report whether its commands load.
bool load_commands(Config& options);
bool loading_commands(const std::string& name);
bool busy();
bool owns_child(pid_t pid);
void check_child_exit();
}  // namespace agent_session
#endif
