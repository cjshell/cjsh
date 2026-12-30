/*
  dialect_services.h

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

#ifndef CJSH_CORE_SRC_DIALECT_DIALECT_SERVICES_H
#define CJSH_CORE_SRC_DIALECT_DIALECT_SERVICES_H

#include <cstddef>
#include <cstdint>
#include <ctime>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class Shell;
class VariableManager;
class AssociativeArray;
struct ArithmeticValue;
struct ic_completion_env_s;

class DialectEditor {
   public:
    virtual ~DialectEditor() = default;
    virtual std::vector<std::string> keymap_names() const = 0;
    virtual bool publish_completions(ic_completion_env_s* env) const = 0;
    virtual bool completing() const = 0;
    virtual void begin(Shell& owner) = 0;
    virtual bool handle_key(std::uint32_t key, Shell& owner) = 0;
    virtual void mode_changed(Shell& owner) = 0;
    virtual bool handle_descriptor(Shell& owner) = 0;
    virtual void finish(Shell& owner) = 0;
    virtual std::string_view parameter_type(std::string_view name) const = 0;
    virtual bool has_parameter(std::string_view name) const = 0;
    virtual void unset_numeric() = 0;
    virtual std::optional<std::string> value(std::string_view name) const = 0;
    virtual bool assign(std::string_view name, const std::string& text, bool append) = 0;
    virtual void push(std::string line, size_t cursor) = 0;
    virtual std::optional<std::string> pop_line() = 0;
};

class DialectHistory {
   public:
    virtual ~DialectHistory() = default;
    struct Event {
        long number;
        std::string text;
        std::optional<std::vector<std::string>> words;
        std::time_t started = std::time(nullptr);
        long duration = 0;
        bool imported = false;
        bool skip_write = false;
    };

    virtual void add(std::string text, std::optional<std::vector<std::string>> words = {}) = 0;
    virtual void start_command(const std::string& text, bool skip_write) = 0;
    virtual bool writes_editor_file() const = 0;
    virtual void save_at_exit() = 0;
    virtual void finish_command() = 0;
    virtual bool temporary() const = 0;
    virtual void update_editor(const std::string& directory) = 0;
    virtual long current_number() const = 0;
    virtual const std::deque<Event>& events() const = 0;
    virtual std::optional<std::string> find(const std::string& key) const = 0;
    virtual std::vector<std::string> words() const = 0;
    virtual void restore_scope(size_t depth) = 0;
    virtual std::optional<int> command(const std::vector<std::string>& args, Shell& owner) = 0;
};

class DialectModules {
   public:
    virtual ~DialectModules() = default;
    virtual std::string describe_parameter(const VariableManager&, const std::string&) = 0;
    virtual const AssociativeArray& table(const VariableManager& variables,
                                          const std::string& name) = 0;
    virtual std::optional<std::string> table_value(const VariableManager& variables,
                                                   const std::string& name,
                                                   const std::string& key) = 0;
    virtual bool write_table(const VariableManager& variables, const std::string& name,
                             const std::string& key, const std::optional<std::string>& value,
                             bool append) = 0;
    virtual bool takes_parameter_name(std::string_view name) const = 0;
    virtual ArithmeticValue call_function(std::string_view name,
                                          const std::vector<ArithmeticValue>& args,
                                          std::string operand, VariableManager* variables) = 0;
    enum class Parameter : std::uint8_t {
        None,
        Autoload,
        Association,
        ReadonlyAssociation,
        Array,
        ReadonlyArray
    };
    virtual Parameter parameter(std::string_view name, bool autoload = true) = 0;
    virtual void hide_parameter(std::string_view name) = 0;
    virtual bool provides_time(std::string_view name) const = 0;
};

// Keep state on the shell. Profiles that share a provider also share its state
// across temporary selections and callbacks.
template <class Service>
class DialectService {
   public:
    using Factory = std::unique_ptr<Service> (*)();

    Service& get(Factory create) {
        for (auto& [factory, service] : instances) {
            if (factory == create) {
                return *service;
            }
        }
        return *instances.emplace_back(create, create()).second;
    }

   private:
    std::vector<std::pair<Factory, std::unique_ptr<Service>>> instances;
};

#endif  // CJSH_CORE_SRC_DIALECT_DIALECT_SERVICES_H
