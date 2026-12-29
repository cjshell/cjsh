/*
  agent_commands.h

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

#ifndef CJSH_CORE_SRC_INTERACTIVE_AGENT_COMMANDS_H
#define CJSH_CORE_SRC_INTERACTIVE_AGENT_COMMANDS_H

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace agent_json {
struct Value;
}

namespace agent_session {
// A command that the user can type after a slash.
struct Command {
    std::string name;
    std::string description;
    // A Codex skill has a file.
    std::string path;
};

struct OptionValue {
    std::string value;
    std::string description;
};

// A setting of the conversation, such as the model. `/name value` changes it.
struct Option {
    std::string name;
    std::string current;
    std::vector<OptionValue> choices;
    // The ACP request and the identifier that change the setting.
    std::string method;
    std::string key;
};

// The first word of a message, such as "/review", and the text after it.
struct Request {
    std::string name;
    std::string argument;
};

struct CodexModel {
    std::string id;
    std::string description;
    std::string effort;
    std::vector<OptionValue> efforts;
};

// The commands that cjsh runs without a request to the server.
const std::vector<Command>& builtin_commands();

bool is_builtin(std::string_view name);

// Read "/name argument". A path such as "/usr/bin" is part of a message.
std::optional<Request> parse_request(std::string_view text);

// Report whether the name is also a file in the root directory, as in "/tmp is full".
bool names_file(const std::string& name);

std::vector<Command> acp_commands(const agent_json::Value& list);

// Add the skills of one `skills/list` result.
std::vector<Command> codex_skills(const agent_json::Value& result);

// Find the skills that a message mentions, such as "$release".
std::vector<const Command*> mentioned_skills(std::string_view text,
                                             const std::vector<Command>& skills);

std::vector<Option> acp_config_options(const agent_json::Value& list);

// Read the model and mode lists of an ACP server that has no `configOptions` for them.
void add_acp_legacy_options(const agent_json::Value& result, std::vector<Option>& options);

void add_codex_models(const agent_json::Value& result, std::vector<CodexModel>& models);

const Option* find_option(const std::vector<Option>& options, std::string_view name);

// Find the offered value that the user means. The comparison ignores case.
// An option without a list accepts all values.
std::optional<std::string> offered_value(const Option& option, const std::string& text);
}  // namespace agent_session
#endif
