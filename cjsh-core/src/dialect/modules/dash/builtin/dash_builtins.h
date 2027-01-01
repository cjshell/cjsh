/*
  dash_builtins.h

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

#ifndef CJSH_CORE_SRC_DIALECT_MODULES_DASH_BUILTIN_DASH_BUILTINS_H
#define CJSH_CORE_SRC_DIALECT_MODULES_DASH_BUILTIN_DASH_BUILTINS_H

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "dialect_builtins.h"

bool dash_nonnegative_number(std::string_view value, int& number);
size_t dash_name_hash(std::string_view name);
std::string dash_quote(const std::string& value);
int dash_alias(Built_ins&, const std::vector<std::string>&);
int dash_cd(Built_ins&, const std::vector<std::string>&);
int dash_command(Built_ins&, const std::vector<std::string>&);
int dash_control_job(Built_ins&, const std::vector<std::string>&);
int dash_declare(Built_ins&, const std::vector<std::string>&);
int dash_exit(Built_ins&, const std::vector<std::string>&);
int dash_getopts(Built_ins&, const std::vector<std::string>&);
int dash_hash(Built_ins&, const std::vector<std::string>&);
int dash_list_jobs(Built_ins&, const std::vector<std::string>&);
int dash_literal(Built_ins&, const std::vector<std::string>&);
int dash_loop(Built_ins&, const std::vector<std::string>&);
int dash_printf(Built_ins&, const std::vector<std::string>&);
int dash_pwd(Built_ins&, const std::vector<std::string>&);
int dash_read(Built_ins&, const std::vector<std::string>&);
int dash_return(Built_ins&, const std::vector<std::string>&);
int dash_source(Built_ins&, const std::vector<std::string>&);
int dash_type(Built_ins&, const std::vector<std::string>&);
int dash_ulimit(Built_ins&, const std::vector<std::string>&);
int dash_umask(Built_ins&, const std::vector<std::string>&);
int dash_unalias(Built_ins&, const std::vector<std::string>&);
int dash_unset(Built_ins&, const std::vector<std::string>&);
int dash_wait(Built_ins&, const std::vector<std::string>&);

namespace config {
size_t parse_dash_optind(std::string_view value, bool restoring = false);
extern const BuiltinTable dash_builtins;
}  // namespace config

#endif  // CJSH_CORE_SRC_DIALECT_MODULES_DASH_BUILTIN_DASH_BUILTINS_H
