/*
  cd_command.h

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

#ifndef CJSH_CORE_SRC_BUILTIN_CD_COMMAND_H
#define CJSH_CORE_SRC_BUILTIN_CD_COMMAND_H

#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

class Shell;

// An empty result leaves the operand unchanged and suppresses CDPATH output.
std::filesystem::path find_cdpath_target(const std::string& directory,
                                         const std::string& current_directory,
                                         bool append_slash = false);
std::string normalize_logical_directory(const std::filesystem::path& path);

// Return false on chdir failure. A later getcwd failure does not undo the change.
bool enter_directory(const std::filesystem::path& path, bool logical_mode,
                     std::string& next_directory, std::error_code& physical_path_error);

std::optional<int> run_directory_hooks(Shell* shell, bool changed);
int cd_command(const std::vector<std::string>& args, std::string& current_directory,
               std::string& previous_directory, Shell* shell = nullptr);

int change_directory(const std::string& dir, std::string& current_directory,
                     std::string& previous_directory, Shell* shell = nullptr,
                     bool logical_mode = true, std::error_code* physical_path_error = nullptr,
                     bool quiet = false);

#endif  // CJSH_CORE_SRC_BUILTIN_CD_COMMAND_H
