/*
  zsh_modules.h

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

#ifndef CJSH_CORE_SRC_DIALECT_MODULES_ZSH_SHELL_ZSH_MODULES_H
#define CJSH_CORE_SRC_DIALECT_MODULES_ZSH_SHELL_ZSH_MODULES_H

#include <array>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "associative_array.h"
#include "dialect_services.h"

class Shell;

class ZshModules final : public DialectModules {
   public:
    const AssociativeArray& table(const VariableManager& variables,
                                  const std::string& name) override;
    std::optional<std::string> table_value(const VariableManager& variables,
                                           const std::string& name,
                                           const std::string& key) override;
    bool write_table(const VariableManager& variables, const std::string& name,
                     const std::string& key, const std::optional<std::string>& value,
                     bool append) override;
    std::string describe_parameter(const VariableManager&, const std::string&) override;
    using Features = std::set<std::string_view>;
    static std::vector<std::string_view> math_features();
    bool takes_parameter_name(std::string_view name) const override;
    ArithmeticValue call_function(std::string_view name, const std::vector<ArithmeticValue>& args,
                                  std::string seed, VariableManager* variables) override;
    struct MathState {
        int gamma_sign = 0;
        std::optional<std::array<unsigned short, 3>> random_seed;
    } math;
    bool loaded(std::string_view module) const;
    bool enabled(std::string_view module, std::string_view feature) const;
    Parameter parameter(std::string_view name, bool autoload = true) override;
    void load_editor();
    void load_completion();
    bool has_compadd() const {
        return disabled.count("b:compadd") == 0;
    }
    void hide_parameter(std::string_view name) override;
    std::vector<std::string_view> module_names() const;
    static std::vector<std::string_view> parameter_names();
    bool provides_time(std::string_view name) const override;
    int command(const std::vector<std::string>& args, Shell& owner);

   private:
    std::map<std::string, AssociativeArray> tables_;
    Features disabled;
    Features hidden;
    // Only the immutable registry supplies the names in this table.
    std::map<std::string_view, Features> active{{"zsh/main", {}}};
};

int strftime_command(const std::vector<std::string>& args, Shell& owner);

ZshModules& zsh_modules(Shell& owner);

#endif  // CJSH_CORE_SRC_DIALECT_MODULES_ZSH_SHELL_ZSH_MODULES_H
