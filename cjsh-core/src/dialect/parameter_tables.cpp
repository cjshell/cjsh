/*
  parameter_tables.cpp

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

#include "variable_manager.h"

#include <optional>
#include <string>

#include "dialect_services.h"
#include "shell.h"
#include "shell_dialect.h"

bool VariableManager::has_parameter_binding(const std::string& name) const {
    return is_local_variable(name) || global_declared_unset.count(name) ||
           global_associative_array_variables.count(name) || global_array_variables.count(name) ||
           has_global_scalar_binding(name);
}

bool VariableManager::module_association(const std::string& name) const {
    if (!config::active_profile().modules || !shell) {
        return false;
    }
    auto kind = shell->dialect_modules().parameter(name, false);
    if (kind == DialectModules::Parameter::Autoload && !is_local_variable(name)) {
        kind = shell->dialect_modules().parameter(name);
    }
    return (kind == DialectModules::Parameter::Association ||
            kind == DialectModules::Parameter::ReadonlyAssociation) &&
           !has_parameter_binding(name);
}

const AssociativeArray* VariableManager::module_table(const std::string& name) const {
    return &shell->dialect_modules().table(*this, name);
}

std::optional<std::string> VariableManager::module_table_value(const std::string& name,
                                                               const std::string& key) const {
    return shell->dialect_modules().table_value(*this, name, key);
}

bool VariableManager::write_module_table(const std::string& name, const std::string& key,
                                         const std::optional<std::string>& value,
                                         bool append) const {
    return shell->dialect_modules().write_table(*this, name, key, value, append);
}
