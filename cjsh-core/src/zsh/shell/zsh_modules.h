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

#ifndef CJSH_CORE_SRC_ZSH_SHELL_ZSH_MODULES_H
#define CJSH_CORE_SRC_ZSH_SHELL_ZSH_MODULES_H

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

class Shell;

class ZshModules {
   public:
    static constexpr const char* function_directory = "/usr/share/cjsh/functions";
    using Features = std::set<std::string_view>;
    static std::vector<std::string_view> math_features();
    struct MathState {
        int gamma_sign = 0;
        std::optional<std::array<unsigned short, 3>> random_seed;
    } math;
    bool loaded(std::string_view module) const;
    bool enabled(std::string_view module, std::string_view feature) const;
    enum class Parameter : std::uint8_t {
        None,
        Autoload,
        Association,
        ReadonlyAssociation,
        Array,
        ReadonlyArray
    };
    Parameter parameter(std::string_view name, bool autoload = true);
    void load_editor();
    void load_completion();
    bool has_compadd() const {
        return disabled.count("b:compadd") == 0;
    }
    void hide_parameter(std::string_view name);
    std::vector<std::string_view> module_names() const;
    static std::vector<std::string_view> parameter_names();
    bool provides_time(std::string_view name) const;
    int command(const std::vector<std::string>& args, Shell& owner);

   private:
    Features disabled;
    Features hidden;
    // Only the immutable registry supplies the names in this table.
    std::map<std::string_view, Features> active{{"zsh/main", {}}};
};

int strftime_command(const std::vector<std::string>& args, Shell& owner);

#endif  // CJSH_CORE_SRC_ZSH_SHELL_ZSH_MODULES_H
