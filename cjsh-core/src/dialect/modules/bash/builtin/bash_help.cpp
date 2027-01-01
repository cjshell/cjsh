/*
  bash_help.cpp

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

#include <algorithm>
#include <array>
#include <optional>
#include <string_view>

#include "dialect/modules/bash/bash_dialect.h"

namespace config {

namespace {

struct HelpOptions {
    std::string_view name;
    std::string_view options;
};

constexpr std::string_view kDeclareOptions = "+acfgilnprtuxAFGI";
constexpr std::string_view kCompletionOptions = "abcdefgjko:prsuvA:G:W:P:S:X:F:C:V:DEI";
constexpr std::string_view kMapfileOptions = "d:u:n:O:tC:c:s:";

// These are the option strings of Bash 5.3.
constexpr std::array<HelpOptions, 36> kHelpOptions = {{
    {".", "p:"},
    {"alias", "p"},
    {"bind", "lvpVPsSXf:q:u:m:r:x:"},
    {"cd", "eLP"},
    {"command", "pvV"},
    {"compgen", kCompletionOptions},
    {"complete", kCompletionOptions},
    {"compopt", "+o:DEI"},
    {"declare", kDeclareOptions},
    {"disown", "ahr"},
    {"enable", "adnpsf:"},
    {"exec", "cla:"},
    {"export", "aAfnp"},
    {"fc", "e:lnrs"},
    {"hash", "dlp:rt"},
    {"help", "dms"},
    {"history", "acd:npsrw"},
    {"jobs", "lpnxrs"},
    {"local", kDeclareOptions},
    {"mapfile", kMapfileOptions},
    {"printf", "v:"},
    {"pwd", "LP"},
    {"read", "ersa:d:i:n:p:t:u:N:E"},
    {"readarray", kMapfileOptions},
    {"readonly", "aAfnp"},
    {"set", "+abefhkmnprtuvxBCEHPTo;"},
    {"shopt", "psuoq"},
    {"source", "p:"},
    {"trap", "lpP"},
    {"type", "afptP"},
    {"typeset", kDeclareOptions},
    {"ulimit", "HSab;c;d;e;f;i;k;l;m;n;p;q;r;s;t;u;v;x;P;R;T;"},
    {"umask", "Sp"},
    {"unalias", "a"},
    {"unset", "fnv"},
    {"wait", "fnp:"},
}};

}  // namespace

std::optional<std::string_view> bash_help_options(std::string_view name) {
    if (name == "coproc") {
        // Bash has a keyword with this name. It runs --help as a command.
        return std::nullopt;
    }
    const auto* entry =
        std::find_if(kHelpOptions.begin(), kHelpOptions.end(),
                     [name](const HelpOptions& candidate) { return candidate.name == name; });
    // The other builtins accept --help only as the first argument.
    return entry != kHelpOptions.end() ? entry->options : std::string_view{};
}

}  // namespace config
