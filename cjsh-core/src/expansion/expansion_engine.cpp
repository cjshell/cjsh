/*
  expansion_engine.cpp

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

#include "expansion_engine.h"
#include "dialect_expansion.h"
#include "dialect_syntax.h"

#include <fnmatch.h>
#include <sys/stat.h>
#include <algorithm>
#include <bitset>
#include <cctype>
#include <cerrno>
#include <clocale>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <exception>
#include <filesystem>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <vector>

#include "directory_stream.h"
#include "interpreter_error.h"
#include "parser_utils.h"
#include "pattern_matcher.h"
#include "quote_info.h"
#include "shell.h"
#include "shell_dialect.h"
#include "shell_env.h"
#include "string_utils.h"

namespace {

bool has_zsh_pattern(std::string_view text) {
    const bool groups = !shell || !shell->get_shell_option(ShellOption::ShGlob);
    size_t depth = 0;
    bool escaped = false;
    for (size_t i = 0; i < text.size(); ++i) {
        const char ch = text[i];
        if (escaped) {
            escaped = false;
        } else if (ch == '\\') {
            escaped = true;
        } else if (ch == '\x1f') {
            escaped = true;
        } else if ((ch == '<' && groups && syntax::number_pattern_size(text.substr(i))) ||
                   ((ch == '#' || ch == '^' || (ch == '~' && i != 0 && i + 1 < text.size())) &&
                    shell && shell->get_shell_option(ShellOption::Extglob))) {
            return true;
        } else if (ch == '(' && groups) {
            ++depth;
        } else if (ch == ')' && depth > 0) {
            --depth;
        } else if (ch == '|' && depth > 0) {
            return true;
        }
    }
    return false;
}

// Keep complex syntax and locale-dependent matching with libc.
std::optional<std::vector<std::string>> expand_simple_glob(const std::string& pattern) {
#if defined(DT_UNKNOWN) && defined(DT_DIR) && defined(DT_LNK)
    const auto c_locale = [](int category) {
        const char* locale = std::setlocale(category, nullptr);
        return locale != nullptr &&
               (std::strcmp(locale, "C") == 0 || std::strcmp(locale, "POSIX") == 0);
    };
    if (!c_locale(LC_COLLATE) || !c_locale(LC_CTYPE) ||
        pattern.find_first_of("\\\x1f~") != std::string::npos ||
        std::any_of(pattern.begin(), pattern.end(),
                    [](unsigned char c) { return c == 0 || c >= 128; })) {
        return std::nullopt;
    }
    const size_t slash = pattern.find_last_of('/');
    const std::string prefix = slash == std::string::npos ? "" : pattern.substr(0, slash + 1);
    const std::string component = pattern.substr(prefix.size());
    if (component.empty() || prefix.find_first_of("*?[") != std::string::npos) {
        return std::nullopt;
    }
    // Bracket classes, collation, and caret negation differ between glob and
    // fnmatch on supported platforms. Preserve libc's behavior for those forms.
    for (const char* complex_bracket : {"[^", "[:", "[.", "[="}) {
        if (component.find(complex_bracket) != std::string::npos) {
            return std::nullopt;
        }
    }
    const std::string directory = prefix.empty() ? "." : prefix;
    auto entries = cjsh_filesystem::open_directory(directory.c_str());
    if (!entries) {
        return std::nullopt;
    }
    std::vector<std::string> matches;
    while (true) {
        errno = 0;
        const dirent* entry = readdir(entries.get());
        if (entry == nullptr) {
            if (errno != 0) {
                return std::nullopt;
            }
            break;
        }
        const std::string name(entry->d_name);
        if (name == "." || name == "..") {
            continue;
        }
        if (std::any_of(name.begin(), name.end(), [](unsigned char c) { return c >= 128; })) {
            return std::nullopt;
        }
        if (fnmatch(component.c_str(), name.c_str(), FNM_PERIOD) != 0) {
            continue;
        }
        matches.push_back(prefix + name);
    }
    std::sort(matches.begin(), matches.end());
    return matches;
#else
    (void)pattern;
    return std::nullopt;
#endif
}

// Return the position of the ] that ends the bracket expression at OPEN, or npos.
size_t bracket_end(const std::string& text, size_t open) {
    size_t pos = open + 1;
    if (pos < text.size() && PatternMatcher::negates_bracket(text[pos])) {
        ++pos;
    }
    if (pos < text.size() && text[pos] == ']') {
        ++pos;
    }
    for (; pos < text.size() && text[pos] != ']'; ++pos) {
        if (text[pos] == '\\') {
            ++pos;
        } else if (text[pos] == '[' && pos + 1 < text.size() &&
                   std::string_view(":.=").find(text[pos + 1]) != std::string_view::npos) {
            const size_t close = text.find(std::string{text[pos + 1], ']'}, pos + 2);
            pos = close == std::string::npos ? pos : close + 1;
        }
    }
    return pos < text.size() ? pos : std::string::npos;
}

// Split TEXT at each DELIMITER that is not in a bracket expression, in a pattern group, or after a
// backslash.
std::vector<std::string> split_pattern_list(const std::string& text, char delimiter) {
    std::vector<std::string> items(1);
    size_t depth = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        const char ch = text[i];
        if (ch == delimiter && depth == 0) {
            items.emplace_back();
            continue;
        }
        size_t length = ch == '\\' && i + 1 < text.size() ? 2 : 1;
        if (ch == '[') {
            const size_t close = bracket_end(text, i);
            length = close == std::string::npos ? 1 : close + 1 - i;
        } else if (ch == '(' && (delimiter == '~' || (i > 0 && config::extglob_enabled &&
                                                      std::string_view("?*+@!").find(text[i - 1]) !=
                                                          std::string_view::npos))) {
            ++depth;
        } else if (ch == ')' && depth > 0) {
            --depth;
        }
        items.back().append(text, i, length);
        i += length - 1;
    }
    return items;
}

// Match PATH with the components of a GLOBIGNORE pattern. Only a * at the end of the pattern
// matches a slash, as in Bash.
bool path_matches(const PatternMatcher& matcher, const std::string& path,
                  const std::vector<std::string>& components) {
    size_t begin = 0;
    for (size_t i = 0; i < components.size(); ++i) {
        const std::string& component = components[i];
        if (begin > path.size()) {
            return false;
        }
        const bool last = i + 1 == components.size();
        const bool escaped_star = component.size() > 1 && component[component.size() - 2] == '\\';
        const bool rest = last && !component.empty() && component.back() == '*' && !escaped_star;
        // A pattern group with a slash applies to the whole text that is left. A bracket
        // expression cannot match a slash.
        const bool whole = component.find('/') != std::string::npos;
        if (whole && component.find('(') == std::string::npos) {
            return false;
        }
        const size_t end = whole ? path.size() : std::min(path.find('/', begin), path.size());
        if (!matcher.matches_pattern(path.substr(begin, end - begin), component)) {
            return false;
        }
        if (rest) {
            return true;
        }
        begin = end + 1;
    }
    return begin > path.size();
}

struct GlobComponent {
    std::string text;
    // The slashes that follow the component in the pattern.
    std::string after;
    bool is_globstar{false};
    bool repeated{false};  // Stands for adjacent ** components.
    bool has_wildcards{false};
    bool has_extglob{false};
    bool allows_hidden{false};
};

struct ParsedGlobPattern {
    // The slashes that start an absolute pattern.
    std::string root;
    bool contains_globstar{false};
    bool contains_extglob{false};
    std::vector<GlobComponent> components;
};

bool component_has_wildcards(const std::string& text) {
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\\' && i + 1 < text.size()) {
            ++i;
        } else if (text[i] == '*' || text[i] == '?' || text[i] == '[') {
            return true;
        }
    }
    return false;
}

bool component_has_extglob(const std::string& text) {
    if (config::dialect_policy().expansion.qualified_globs && has_zsh_pattern(text)) {
        return true;
    }
    if (!config::extglob_enabled) {
        return false;
    }
    for (size_t i = 0; i + 1 < text.size(); ++i) {
        if (text[i] == '\\' && i + 1 < text.size()) {
            ++i;
            continue;
        }
        if ((text[i] == '?' || text[i] == '*' || text[i] == '+' || text[i] == '@' ||
             text[i] == '!') &&
            text[i + 1] == '(') {
            return true;
        }
    }
    return false;
}

bool is_hidden_name(const std::string& name) {
    return !name.empty() && name[0] == '.';
}

void append_component(ParsedGlobPattern& pattern, std::string component, std::string after,
                      bool globstar) {
    // adjacent ** components match the same paths as one, and each one multiplies
    // the directory walk, so keep only the first.
    if (globstar && component == "**" && !pattern.components.empty() &&
        pattern.components.back().is_globstar) {
        pattern.components.back().after = std::move(after);
        pattern.components.back().repeated = true;
        return;
    }
    GlobComponent parsed_component;
    parsed_component.text = std::move(component);
    parsed_component.after = std::move(after);
    parsed_component.is_globstar = globstar && parsed_component.text == "**";
    parsed_component.has_extglob = component_has_extglob(parsed_component.text);
    parsed_component.has_wildcards = parsed_component.is_globstar ||
                                     component_has_wildcards(parsed_component.text) ||
                                     parsed_component.has_extglob;
    parsed_component.allows_hidden =
        !parsed_component.text.empty() &&
        (parsed_component.text.front() == '.' ||
         (parsed_component.text.size() > 1 && parsed_component.text[0] == '\\' &&
          parsed_component.text[1] == '.'));
    pattern.contains_globstar = pattern.contains_globstar || parsed_component.is_globstar;
    pattern.contains_extglob = pattern.contains_extglob || parsed_component.has_extglob;
    pattern.components.push_back(std::move(parsed_component));
}

std::string preserve_quoted_glob_chars(const std::string& pattern) {
    std::string result;
    result.reserve(pattern.size());
    for (size_t i = 0; i < pattern.size(); ++i) {
        if (pattern[i] != '\x1f' || i + 1 == pattern.size()) {
            result += pattern[i];
            continue;
        }
        const char quoted = pattern[++i];
        if (quoted == '\x1f') {
            result += quoted;
        } else {
            if (quoted != '/') {
                result += '\\';
            }
            result += quoted;
        }
    }
    return result;
}

// Return the position of the slash that ends the component at BEGIN, or the end of PATTERN. In Zsh,
// a slash in a bracket belongs to the bracket.
size_t component_end(const std::string& pattern, size_t begin) {
    const size_t slash = std::min(pattern.find('/', begin), pattern.size());
    if (!config::dialect_policy().expansion.qualified_globs || slash == pattern.size()) {
        return slash;
    }
    for (size_t i = begin; i < pattern.size(); ++i) {
        if (pattern[i] == '\\') {
            ++i;
        } else if (pattern[i] == '/') {
            return i;
        } else if (pattern[i] == '[') {
            size_t close = i + 1;
            close += close < pattern.size() && (pattern[close] == '!' || pattern[close] == '^');
            close += close < pattern.size() && pattern[close] == ']';
            while (close < pattern.size() && pattern[close] != ']') {
                const size_t name_end = pattern.compare(close, 2, "[:") == 0
                                            ? pattern.find(":]", close + 2)
                                            : std::string::npos;
                if (name_end != std::string::npos) {
                    close = name_end + 2;
                } else {
                    close += pattern[close] == '\\' ? 2 : 1;
                }
            }
            i = close < pattern.size() ? close : i;
        }
    }
    return pattern.size();
}

ParsedGlobPattern parse_glob_pattern(const std::string& pattern, bool globstar) {
    ParsedGlobPattern parsed;
    size_t pos = std::min(pattern.find_first_not_of('/'), pattern.size());
    parsed.root = pattern.substr(0, pos);
    while (pos < pattern.size()) {
        const size_t end = component_end(pattern, pos);
        const size_t next = std::min(pattern.find_first_not_of('/', end), pattern.size());
        // Zsh recurses for **/ and treats a final ** as a single *.
        append_component(parsed, pattern.substr(pos, end - pos), pattern.substr(end, next - end),
                         globstar && (end < pattern.size() ||
                                      !config::dialect_policy().expansion.qualified_globs));
        pos = next;
    }
    return parsed;
}

// Remove each backslash that quotes the next character.
std::string remove_pattern_escapes(const std::string& text) {
    std::string result;
    result.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\\' && i + 1 < text.size()) {
            ++i;
        }
        result += text[i];
    }
    return result;
}

// True when PATH names a file. A slash at the end of PATH requires a directory.
bool path_exists(const std::string& path) {
    struct stat info{};
    return lstat(path.c_str(), &info) == 0;
}

struct GlobOptions {
    bool dotglob = false;
    bool nocaseglob = false;
    bool globskipdots = true;
    bool globasciiranges = false;
    bool directory_order = false;
};

// Call VISIT for each entry of the directory HEAD. An empty HEAD is the current directory. Return
// false if HEAD is not a readable directory.
template <typename Visit>
bool for_each_entry(const std::string& head, Visit visit) {
    std::error_code error;
    std::filesystem::directory_iterator entries(head.empty() ? "." : head, error);
    const bool opened = !error;
    for (; !error && entries != std::filesystem::directory_iterator(); entries.increment(error)) {
        visit(*entries);
    }
    return opened;
}

// Add each file and directory below the directory HEAD. List a symbolic link without a visit of
// its target.
void append_tree(const std::string& head, const GlobComponent& globstar,
                 std::vector<std::string>& matches, const GlobOptions& opts) {
    for_each_entry(head, [&](const std::filesystem::directory_entry& entry) {
        const std::string name = entry.path().filename().string();
        if (!opts.dotglob && is_hidden_name(name)) {
            return;
        }
        std::error_code type_ec;
        const bool is_dir = entry.is_directory(type_ec);
        const bool link = is_dir && entry.is_symlink(type_ec);
        if ((is_dir && (!link || !config::dialect_policy().expansion.qualified_globs)) ||
            globstar.after.empty()) {
            matches.push_back(head + name + globstar.after);
        }
        if (is_dir && !link) {
            append_tree(head + name + '/', globstar, matches, opts);
        }
    });
}

// Match the components of PATTERN from INDEX. HEAD is the text of the matched components and the
// slashes after them, so each match keeps the slashes of the pattern.
void walk_pattern(const ParsedGlobPattern& pattern, size_t index, const std::string& head,
                  std::vector<std::string>& matches, const GlobOptions& opts) {
    const GlobComponent& component = pattern.components[index];
    const bool last = index + 1 == pattern.components.size();

    if (component.is_globstar && last) {
        std::error_code directory_ec;
        if (!std::filesystem::is_directory(head.empty() ? "." : head, directory_ec)) {
            return;
        }
        // The start directory is a match, except the current directory of a pattern without a
        // prefix. After a literal prefix, it has a slash.
        if (!head.empty()) {
            const bool literal_prefix =
                !component.repeated &&
                std::none_of(pattern.components.begin(), pattern.components.end() - 1,
                             [](const GlobComponent& previous) { return previous.has_wildcards; });
            const size_t slashes = literal_prefix || !component.after.empty()
                                       ? 0
                                       : pattern.components[index - 1].after.size();
            matches.push_back(head.substr(0, head.size() - slashes));
        }
        append_tree(head, component, matches, opts);
        return;
    }

    if (component.is_globstar) {
        walk_pattern(pattern, index + 1, head, matches, opts);
        for_each_entry(head, [&](const std::filesystem::directory_entry& entry) {
            const std::string name = entry.path().filename().string();
            std::error_code type_ec;
            if ((!opts.dotglob && is_hidden_name(name)) || !entry.is_directory(type_ec)) {
                return;
            }
            // The walk does not go below a symbolic link to a directory. After a directory
            // prefix, the link itself is a match, as in bash.
            const bool link = entry.is_symlink(type_ec);
            if (!link || (!config::dialect_policy().expansion.qualified_globs &&
                          (index > 0 || !pattern.root.empty()))) {
                walk_pattern(pattern, index + (link ? 1 : 0), head + name + '/', matches, opts);
            }
        });
        return;
    }

    // A match of the last component needs no search permission for its directory, as in Bash.
    // A literal name or a slash after the name needs the file itself.
    const auto add = [&](const std::string& name, bool listed) {
        const std::string path = head + name + component.after;
        if (!last) {
            walk_pattern(pattern, index + 1, path, matches, opts);
        } else if ((listed && component.after.empty()) || path_exists(path)) {
            matches.push_back(path);
        }
    };

    if (!component.has_wildcards) {
        add(remove_pattern_escapes(component.text), false);
        return;
    }

    int fnmatch_flags = opts.dotglob ? 0 : FNM_PERIOD;
#ifdef FNM_CASEFOLD
    if (opts.nocaseglob) {
        fnmatch_flags |= FNM_CASEFOLD;
    }
#endif
    PatternMatcher pattern_matcher;
    const auto& expansion = config::dialect_policy().expansion;
    const bool use_pattern_matcher =
        component.has_extglob || expansion.byte_strings ||
        ((opts.globasciiranges || !expansion.caret_negates || expansion.portable_bracket_classes) &&
         component.text.find('[') != std::string::npos);
    auto check_entry = [&](const std::string& name) {
        if (!component.allows_hidden && !opts.dotglob && is_hidden_name(name)) {
            return;
        }
        bool component_matches = false;
        if (use_pattern_matcher) {
            if (opts.nocaseglob) {
                component_matches = pattern_matcher.matches_pattern(
                    string_utils::to_lower_copy(name), string_utils::to_lower_copy(component.text));
            } else {
                component_matches = pattern_matcher.matches_pattern(name, component.text);
            }
        } else {
            component_matches = fnmatch(component.text.c_str(), name.c_str(), fnmatch_flags) == 0;
        }
        if (component_matches) {
            add(name, true);
        }
    };

    const bool opened = for_each_entry(head, [&](const std::filesystem::directory_entry& entry) {
        check_entry(entry.path().filename().string());
    });
    if (opened && !opts.globskipdots && component.allows_hidden) {
        check_entry(".");
        check_entry("..");
    }
}

std::vector<std::string> expand_path_pattern(const ParsedGlobPattern& pattern,
                                             const GlobOptions& opts = {}) {
    std::vector<std::string> matches;
    if (pattern.components.empty()) {
        return matches;
    }
    walk_pattern(pattern, 0, pattern.root, matches, opts);
    if (opts.directory_order) {
        std::unordered_set<std::string> seen;
        matches.erase(std::remove_if(matches.begin(), matches.end(),
                                     [&](const auto& item) { return !seen.insert(item).second; }),
                      matches.end());
        return matches;
    }
    // sort in the locale's collation order, as bash does.
    std::sort(matches.begin(), matches.end(), [](const std::string& a, const std::string& b) {
        return std::strcoll(a.c_str(), b.c_str()) < 0;
    });
    (void)matches.erase(std::unique(matches.begin(), matches.end()), matches.end());
    return matches;
}

// BRACE_CCL returns unique bytes in ascending order, even with MULTIBYTE.
std::vector<std::string> brace_character_class(std::string_view content) {
    std::bitset<256> bytes;
    std::optional<unsigned char> previous;
    bool range = false;
    for (size_t i = 0; i < content.size(); ++i) {
        if (content[i] == '\x1f' && i + 1 < content.size()) {
            ++i;
        }
        const auto value = static_cast<unsigned char>(content[i]);
        if (value == '-' && previous && !range && i + 1 < content.size()) {
            range = true;
            continue;
        }
        if (range) {
            if (value < *previous) {
                bytes.set('-');
            }
            for (auto ch = *previous; ch < value; ++ch) {
                bytes.set(ch);
            }
            range = false;
        }
        bytes.set(value);
        previous = value;
    }
    std::vector<std::string> items;
    items.reserve(bytes.count());
    for (size_t i = 0; i < bytes.size(); ++i) {
        if (bytes.test(i)) {
            items.emplace_back(1, static_cast<char>(i));
        }
    }
    return items;
}

struct BraceRange {
    long long first = 0;
    long long last = 0;
    long long step = 1;
    size_t width = 0;
    enum class Type : std::uint8_t {
        Number,
        Byte,
        Character
    };
    Type type = Type::Number;
};

// Interpret each range once, while selecting the outermost expandable group.
std::optional<BraceRange> parse_brace_range(const std::string& text, const Shell* active) {
    const size_t dots = text.find("..");
    if (dots == std::string::npos) {
        return std::nullopt;
    }
    const size_t next = text.find("..", dots + 2);
    const auto first = text.substr(0, dots);
    const auto last = text.substr(dots + 2, next - (dots + 2));
    const auto step = next == std::string::npos ? std::string{} : text.substr(next + 2);
    const bool zsh = config::dialect_policy().expansion.extended_brace_ranges;

    const auto number = [zsh](const std::string& value, long long& result) {
        if (value.empty() || std::isspace(static_cast<unsigned char>(value.front())) != 0 ||
            (zsh && value.front() == '+')) {
            return false;
        }
        size_t used = 0;
        try {
            result = std::stoll(value, &used, 10);
        } catch (const std::exception&) {
            return false;
        }
        return used == value.size();
    };
    BraceRange range;
    if (next != std::string::npos && !number(step, range.step)) {
        return std::nullopt;
    }
    if (number(first, range.first) && number(last, range.last)) {
        const auto padded = [](const std::string& value) {
            const size_t sign = value.front() == '-' ? 1U : 0U;
            return value.size() > sign + 1 && value[sign] == '0';
        };
        if (zsh) {
            for (const auto* field : {&first, &last, &step}) {
                if (!field->empty() && (*field)[field->front() == '-' ? 1U : 0U] == '0') {
                    range.width = field->size();
                    break;
                }
            }
        } else if ((padded(first) || padded(last))) {
            range.width = std::max(first.size(), last.size());
        }
    } else if (first.size() == 1 && last.size() == 1) {
        const auto a = static_cast<unsigned char>(first.front());
        const auto b = static_cast<unsigned char>(last.front());
        if (zsh ? next != std::string::npos
                : !((std::islower(a) && std::islower(b)) || (std::isupper(a) && std::isupper(b)))) {
            return std::nullopt;
        }
        range.first = a;
        range.last = b;
        range.type = BraceRange::Type::Byte;
    } else if (zsh && next == std::string::npos && MB_CUR_MAX > 1 && active &&
               active->get_shell_option(ShellOption::Multibyte)) {
        const auto decode = [](const std::string& text, long long& result) {
            std::mbstate_t state{};
            wchar_t value{};
            if (text.empty() ||
                std::mbrtowc(&value, text.data(), text.size(), &state) != text.size()) {
                return false;
            }
            result = value;
            return true;
        };
        if (!decode(first, range.first) || !decode(last, range.last)) {
            return std::nullopt;
        }
        range.type = BraceRange::Type::Character;
    } else {
        return std::nullopt;
    }

    // Check the signed distance before taking a magnitude or reversing the range.
    long long distance = 0;
    if (range.step == std::numeric_limits<long long>::min() ||
        __builtin_sub_overflow(range.last, range.first, &distance) ||
        distance < std::numeric_limits<long long>::min() + 3 ||
        distance > std::numeric_limits<long long>::max() - 2) {
        return std::nullopt;
    }
    if (range.step == 0) {
        if (zsh) {
            return range;  // Zsh removes just the braces around a zero-step range.
        }
        range.step = 1;
    }
    if (zsh && range.step < 0) {
        // Reverse the generated values. The final value can precede the endpoint.
        std::swap(range.first, range.last);
        range.first -= distance % range.step;
    }
    range.step = std::llabs(range.step);
    return range;
}

}  // namespace

ExpansionEngine::ExpansionEngine(Shell* shell) : shell(shell) {
}

std::optional<size_t> ExpansionEngine::brace_range_size(std::string_view text) const {
    const auto range = parse_brace_range(remove_escape_markers(std::string(text)), shell);
    if (!range) {
        return std::nullopt;
    }
    if (range->step == 0) {
        return size_t{1};
    }
    return static_cast<size_t>(std::llabs(range->last - range->first) / range->step) + 1U;
}

std::vector<std::string> ExpansionEngine::expand_braces(const std::string& pattern) {
    if (!config::dialect_policy().expansion.brace_expansion ||
        (shell && !shell->get_shell_option(ShellOption::BraceExpand))) {
        return {pattern};
    }

    bool exceeded = false;
    std::vector<std::string> expanded =
        expand_braces_impl(pattern, 0, MAX_BRACE_PRODUCT_SIZE, exceeded);
    if (exceeded) {
        return {pattern};
    }
    return expanded;
}

std::vector<std::string> ExpansionEngine::expand_braces_impl(const std::string& pattern,
                                                             size_t depth, size_t max_results,
                                                             bool& exceeded) {
    struct BraceGroup {
        size_t open;
        bool comma = false;
        bool dot = false;
    };
    struct BraceSegment {
        std::string prefix;
        std::vector<std::string> items;
        bool is_range = false;
    };

    std::vector<BraceSegment> segments;
    size_t cursor = 0;
    size_t total_count = 1;

    while (cursor < pattern.size()) {
        std::vector<BraceGroup> groups;
        std::optional<BraceGroup> selected;
        std::optional<BraceRange> range;
        size_t close_pos = 0;
        for (size_t pos = cursor; pos < pattern.size(); ++pos) {
            if (pattern[pos] == '\x1F') {
                ++pos;
            } else if (pattern[pos] == '{') {
                groups.push_back({pos});
            } else if (!groups.empty()) {
                auto& group = groups.back();
                if (pattern[pos] == '}') {
                    if (!selected || group.open < selected->open) {
                        std::optional<BraceRange> candidate;
                        if (!group.comma && group.dot) {
                            candidate =
                                parse_brace_range(remove_escape_markers(pattern.substr(
                                                      group.open + 1, pos - group.open - 1)),
                                                  shell);
                        }
                        if (group.comma || candidate ||
                            (pos > group.open + 1 &&
                             config::dialect_policy().expansion.extended_brace_ranges && shell &&
                             shell->get_shell_option(ShellOption::BraceCcl))) {
                            selected = group;
                            range = candidate;
                            close_pos = pos;
                        }
                    }
                    groups.pop_back();
                    if (groups.empty() && selected) {
                        break;
                    }
                } else if (pattern[pos] == ',') {
                    group.comma = true;
                } else if (pattern[pos] == '.') {
                    group.dot = true;
                }
            }
        }
        if (!selected) {
            break;
        }
        if (depth >= MAX_BRACE_NESTING_DEPTH) {
            exceeded = true;
            return {};
        }

        const size_t open_pos = selected->open;
        std::string prefix = pattern.substr(cursor, open_pos - cursor);
        std::string content = pattern.substr(open_pos + 1, close_pos - open_pos - 1);
        const size_t max_group_items = std::min(MAX_EXPANSION_SIZE, max_results / total_count);
        if (max_group_items == 0) {
            exceeded = true;
            return {};
        }

        std::vector<std::string> items;
        if (range) {
            const auto& [first, last, step, width, type] = *range;
            if (step == 0) {
                items.push_back(std::move(content));
            } else {
                const auto size = static_cast<size_t>(std::llabs(last - first) / step) + 1U;
                if (size > max_group_items) {
                    exceeded = true;
                    return {};
                }
                items.reserve(size);
                if (type == BraceRange::Type::Character) {
                    expand_range(static_cast<wchar_t>(first), static_cast<wchar_t>(last), items,
                                 step);
                } else if (type == BraceRange::Type::Byte) {
                    expand_range(static_cast<char>(first), static_cast<char>(last), items, step);
                } else {
                    expand_range(first, last, items, step, width);
                }
            }
        } else if (!selected->comma) {
            items = brace_character_class(content);
        } else {
            std::vector<std::string> options;
            size_t start = 0;
            int brace_depth = 0;
            for (size_t i = 0; i <= content.size(); ++i) {
                if (i == content.size() || (content[i] == ',' && brace_depth == 0)) {
                    (void)options.emplace_back(content.substr(start, i - start));
                    start = i + 1;
                } else if (content[i] == '\x1F') {
                    ++i;
                } else if (content[i] == '{') {
                    brace_depth++;
                } else if (content[i] == '}') {
                    brace_depth--;
                }
            }
            if (options.size() > max_group_items) {
                exceeded = true;
                return {};
            }
            items.reserve(options.size());
            for (const auto& option : options) {
                if (items.size() >= max_group_items) {
                    exceeded = true;
                    return {};
                }
                if (option.find('{') == std::string::npos) {
                    items.push_back(option);
                    continue;
                }
                std::vector<std::string> expanded_options =
                    expand_braces_impl(option, depth + 1, max_group_items - items.size(), exceeded);
                if (exceeded || expanded_options.size() > max_group_items - items.size()) {
                    exceeded = true;
                    return {};
                }
                for (auto& expanded_option : expanded_options) {
                    items.push_back(std::move(expanded_option));
                }
            }
        }

        if (items.empty() || items.size() > max_group_items) {
            exceeded = true;
            return {};
        }
        total_count *= items.size();
        segments.push_back({std::move(prefix), std::move(items), !selected->comma});
        cursor = close_pos + 1;
    }

    if (segments.empty()) {
        return {pattern};
    }

    // Preserve the MAX_EXPANSION_SIZE ceiling for each range multiplied by its suffix.
    size_t suffix_count = 1;
    for (size_t seg_idx = segments.size(); seg_idx > 0; --seg_idx) {
        const auto& segment = segments[seg_idx - 1];
        if (segment.is_range && segment.items.size() > MAX_EXPANSION_SIZE / suffix_count) {
            exceeded = true;
            return {};
        }
        suffix_count *= segment.items.size();
    }

    const std::string_view tail = std::string_view(pattern).substr(cursor);
    std::vector<std::string> result;
    result.reserve(total_count);
    std::vector<size_t> indices(segments.size(), 0);

    for (;;) {
        size_t combined_len = tail.size();
        for (size_t seg_idx = 0; seg_idx < segments.size(); ++seg_idx) {
            combined_len +=
                segments[seg_idx].prefix.size() + segments[seg_idx].items[indices[seg_idx]].size();
        }
        std::string combined;
        combined.reserve(combined_len);
        for (size_t seg_idx = 0; seg_idx < segments.size(); ++seg_idx) {
            combined += segments[seg_idx].prefix;
            combined += segments[seg_idx].items[indices[seg_idx]];
        }
        combined += tail;
        result.push_back(std::move(combined));

        size_t pos = segments.size();
        while (pos > 0) {
            --pos;
            if (++indices[pos] < segments[pos].items.size()) {
                break;
            }
            indices[pos] = 0;
            if (pos == 0) {
                return result;
            }
        }
    }
}

// Compare digit runs by magnitude without converting them to a machine integer.
std::string ExpansionEngine::apply_modifiers(std::string value, std::string_view modifiers,
                                             ModifierSource source) {
    if (const auto* expansion = config::active_profile().expansion) {
        return expansion->modify(std::move(value), modifiers, source);
    }
    return value;
}

bool ExpansionEngine::glob_sort_less(std::string_view left, std::string_view right, bool numeric,
                                     bool ignore_case) {
    const auto number = [](std::string_view& value) {
        const auto digits = value.substr(0, value.find_first_not_of("0123456789"));
        value.remove_prefix(digits.size());
        return digits.substr(std::min(digits.size(), digits.find_first_not_of('0')));
    };
    while (!left.empty() && !right.empty()) {
        const auto a = static_cast<unsigned char>(left.front());
        const auto b = static_cast<unsigned char>(right.front());
        if (numeric && std::isdigit(a) && std::isdigit(b)) {
            const auto left_text = left;
            const auto right_text = right;
            const auto lhs = number(left);
            const auto rhs = number(right);
            if (lhs.size() != rhs.size()) {
                return lhs.size() < rhs.size();
            }
            if (lhs != rhs) {
                return lhs < rhs;
            }
            if (left_text.size() - left.size() != right_text.size() - right.size()) {
                return left_text < right_text;
            }
            continue;
        }
        const int lhs = ignore_case ? std::tolower(a) : a;
        const int rhs = ignore_case ? std::tolower(b) : b;
        if (lhs != rhs) {
            return lhs < rhs;
        }
        left.remove_prefix(1);
        right.remove_prefix(1);
    }
    return left.empty() && !right.empty();
}

std::vector<std::string> ExpansionEngine::expand_wildcards(const std::string& pattern) {
    std::vector<std::string> result;

    result.reserve(4);

    if (shell != nullptr && shell->get_shell_option(ShellOption::Noglob)) {
        result.push_back(pattern);
        return result;
    }
    const auto& policy = config::dialect_policy();
    if (policy.expansion.qualified_globs &&
        ((!config::extglob_enabled && syntax::has_extglob_operator(pattern)) ||
         syntax::has_unclosed_glob_bracket(pattern))) {
        if (shell != nullptr && !shell->get_shell_option(ShellOption::BadPattern)) {
            return {pattern};
        }
        throw InterpreterError("bad pattern: " + pattern, InterpreterError::Kind::GlobNoMatch);
    }

    bool has_wildcards = false;
    bool has_bracket = false;

    // A leading ] belongs to the set, including after a negation marker.
    auto has_bracket_wildcard = [&](size_t open_index) {
        size_t first = open_index + 1;
        if (first < pattern.length() && PatternMatcher::negates_bracket(pattern[first])) {
            ++first;
        }
        if (first < pattern.length() && pattern[first] == ']') {
            ++first;
        }
        for (size_t i = first; i < pattern.length(); ++i) {
            char c = pattern[i];
            if (c == '\x1F' && i + 1 < pattern.length()) {
                ++i;
                continue;
            }
            if (c == ']') {
                return i > open_index + 1;
            }
            // Zsh reports a bracket with a slash as a pattern without matches.
            if (c == '/' && !policy.expansion.qualified_globs) {
                return false;
            }
        }
        return false;
    };

    for (size_t i = 0; i < pattern.length(); ++i) {
        char c = pattern[i];

        if (c == '\x1F' && i + 1 < pattern.length()) {
            i++;
            continue;
        }
        // a backslash from an expansion escapes the next character. a word with only
        // escaped special characters is not a pattern and keeps its backslashes,
        // as in Bash.
        if (c == '\\' && i + 1 < pattern.length()) {
            i++;
            continue;
        }

        if (c == '[' && has_bracket_wildcard(i)) {
            has_wildcards = true;
            has_bracket = true;
        } else if (c == '*' || c == '?') {
            has_wildcards = true;
        }
        if (config::extglob_enabled && i + 1 < pattern.length() && pattern[i + 1] == '(' &&
            (c == '+' || c == '@' || c == '!')) {
            has_wildcards = true;
            break;
        }
    }
    if (policy.expansion.qualified_globs && has_zsh_pattern(pattern)) {
        has_wildcards = true;
    }

    std::string unescaped = remove_escape_markers(pattern);
    syntax::GlobQualifiers qualifiers;
    size_t pattern_size = pattern.size();
    if (policy.expansion.qualified_globs &&
        (!shell || !shell->get_shell_option(ShellOption::ShGlob))) {
        const size_t open = pattern.rfind('(');
        if (open != std::string::npos) {
            if (auto parsed = syntax::glob_qualifiers(std::string_view(pattern).substr(open))) {
                qualifiers = std::move(*parsed);
                pattern_size = open;
            }
        }
    }
    if (!has_wildcards && pattern_size == pattern.size()) {
        result.push_back(unescaped);
        return result;
    }
    std::string matching_pattern = preserve_quoted_glob_chars(pattern.substr(0, pattern_size));

    // A top-level Zsh exclusion matches the complete path, including directory separators.
    std::vector<std::string> excluded_paths;
    if (policy.expansion.qualified_globs && shell &&
        shell->get_shell_option(ShellOption::Extglob) &&
        matching_pattern.find('~') != std::string::npos) {
        auto parts = split_pattern_list(matching_pattern, '~');
        if (parts.size() > 1 && !parts.front().empty() && !parts.back().empty()) {
            matching_pattern = std::move(parts.front());
            excluded_paths.assign(std::make_move_iterator(parts.begin() + 1),
                                  std::make_move_iterator(parts.end()));
        }
    }
    const bool non_posix = !config::is_posix_mode();
    const bool globstar_enabled =
        non_posix && shell != nullptr && shell->get_shell_option(ShellOption::Globstar);
    const bool nullglob_enabled = qualifiers.nullglob.value_or(
        non_posix && shell != nullptr && shell->get_shell_option(ShellOption::Nullglob));
    const bool failglob_enabled =
        non_posix && shell != nullptr && shell->get_shell_option(ShellOption::Failglob);
    const std::string globignore =
        policy.expansion.globignore ? cjsh_env::active_globignore() : std::string{};
    const bool has_globignore = !globignore.empty();
    const bool globasciiranges_enabled =
        shell != nullptr && shell->get_shell_option(ShellOption::Globasciiranges);
    const bool globskipdots_enabled =
        has_globignore || shell == nullptr || shell->get_shell_option(ShellOption::Globskipdots);
    const GlobOptions glob_opts{
        qualifiers.dots.value_or(non_posix && shell != nullptr &&
                                 shell->get_shell_option(ShellOption::Dotglob)),
        non_posix && shell != nullptr && shell->get_shell_option(ShellOption::Nocaseglob),
        globskipdots_enabled, globasciiranges_enabled, qualifiers.order == 'N'};

    auto finish_no_match = [&]() -> std::vector<std::string> {
        if (failglob_enabled && !(policy.expansion.qualified_globs && nullglob_enabled)) {
            throw InterpreterError("no match: " + unescaped, InterpreterError::Kind::GlobNoMatch);
        }
        if (nullglob_enabled) {
            return {};
        }
        return {std::move(unescaped)};
    };

    auto filter_matches = [&](std::vector<std::string> candidates) -> std::vector<std::string> {
        if (!excluded_paths.empty()) {
            PatternMatcher matcher;
            const auto exclude = [&](const std::string& path) {
                return std::any_of(
                    excluded_paths.begin(), excluded_paths.end(),
                    [&](const auto& item) { return matcher.matches_pattern(path, item); });
            };
            candidates.erase(std::remove_if(candidates.begin(), candidates.end(), exclude),
                             candidates.end());
            if (candidates.empty()) {
                return finish_no_match();
            }
        }
        if (!qualifiers.filters.empty()) {
            const auto reject = [&](const std::string& path) {
                for (const auto& filter : qualifiers.filters) {
                    struct stat info{};
                    if ((filter.follow ? stat(path.c_str(), &info) : lstat(path.c_str(), &info)) !=
                        0) {
                        return true;
                    }
                    const auto mode = info.st_mode;
                    bool matches = false;
                    switch (filter.type) {
                        case '.':
                            matches = S_ISREG(mode);
                            break;
                        case '/':
                            matches = S_ISDIR(mode);
                            break;
                        case '@':
                            matches = S_ISLNK(mode);
                            break;
                        case 'x':
                            matches = (mode & S_IXUSR) != 0;
                            break;
                        case '*':
                            matches = S_ISREG(mode) && (mode & (S_IXUSR | S_IXGRP | S_IXOTH)) != 0;
                            break;
                        case 'F': {
                            std::error_code error;
                            matches =
                                S_ISDIR(mode) && !std::filesystem::is_empty(path, error) && !error;
                            break;
                        }
                    }
                    if (matches == filter.invert) {
                        return true;
                    }
                }
                return false;
            };
            candidates.erase(std::remove_if(candidates.begin(), candidates.end(), reject),
                             candidates.end());
            if (candidates.empty()) {
                return finish_no_match();
            }
        }
        if (policy.expansion.qualified_globs) {
            // Zsh applies modifiers before it sorts or selects the results.
            const bool numeric = qualifiers.numeric.value_or(
                shell && shell->get_shell_option(ShellOption::NumericGlobSort));
            const auto modify = [&](std::string& path) {
                if (!qualifiers.modifiers.empty()) {
                    path = apply_modifiers(std::move(path), qualifiers.modifiers,
                                           ModifierSource::Glob);
                }
            };
            if (qualifiers.order == 'm') {
                std::vector<std::pair<std::filesystem::file_time_type, std::string>> files;
                files.reserve(candidates.size());
                for (auto& path : candidates) {
                    std::error_code error;
                    const auto time = std::filesystem::last_write_time(path, error);
                    modify(path);
                    files.emplace_back(time, std::move(path));
                }
                std::stable_sort(files.begin(), files.end(),
                                 [](const auto& a, const auto& b) { return a.first > b.first; });
                for (size_t i = 0; i < files.size(); ++i) {
                    candidates[i] = std::move(files[i].second);
                }
            } else {
                for (auto& path : candidates) {
                    modify(path);
                }
                if (qualifiers.order == 'n' && (numeric || !qualifiers.modifiers.empty())) {
                    std::sort(candidates.begin(), candidates.end(),
                              [&](const auto& a, const auto& b) {
                                  return numeric ? glob_sort_less(a, b, true, false)
                                                 : std::strcoll(a.c_str(), b.c_str()) < 0;
                              });
                }
            }
            if (qualifiers.reverse) {
                std::reverse(candidates.begin(), candidates.end());
            }
            const auto size = static_cast<long long>(candidates.size());
            const auto offset = [&](long long value) {
                return value < 0 ? size + value : value - 1;
            };
            const auto begin = std::clamp(offset(qualifiers.first), 0LL, size);
            const auto end = std::clamp(offset(qualifiers.last) + 1, begin, size);
            candidates.erase(candidates.begin() + end, candidates.end());
            candidates.erase(candidates.begin(), candidates.begin() + begin);
        }
        if (!has_globignore || candidates.empty()) {
            return candidates;
        }
        std::vector<std::vector<std::string>> ignore_patterns;
        for (const auto& item : split_pattern_list(globignore, ':')) {
            if (!item.empty()) {
                ignore_patterns.push_back(split_pattern_list(
                    glob_opts.nocaseglob ? string_utils::to_lower_copy(item) : item, '/'));
            }
        }
        PatternMatcher matcher;
        std::vector<std::string> filtered;
        filtered.reserve(candidates.size());
        for (auto& candidate : candidates) {
            std::string_view check_view(candidate);
            while (check_view.size() > 1 && check_view.back() == '/') {
                check_view.remove_suffix(1);
            }
            const size_t slash = check_view.find_last_of('/');
            const std::string_view leaf =
                slash == std::string_view::npos ? check_view : check_view.substr(slash + 1);
            if (leaf == "." || leaf == "..") {
                continue;
            }
            const std::string probe =
                glob_opts.nocaseglob ? string_utils::to_lower_copy(candidate) : candidate;
            const bool ignored =
                std::any_of(ignore_patterns.begin(), ignore_patterns.end(),
                            [&](const auto& pattern_components) {
                                return path_matches(matcher, probe, pattern_components);
                            });
            if (!ignored) {
                filtered.push_back(std::move(candidate));
            }
        }
        if (filtered.empty()) {
            return finish_no_match();
        }
        return filtered;
    };

    const ParsedGlobPattern parsed = parse_glob_pattern(matching_pattern, globstar_enabled);
    // A simple pattern can use a single directory scan. The walker handles dialect rules.
    const bool simple = has_wildcards && !glob_opts.directory_order && !parsed.contains_globstar &&
                        !parsed.contains_extglob && !has_bracket && !glob_opts.dotglob &&
                        !glob_opts.nocaseglob && glob_opts.globskipdots && !has_globignore &&
                        pattern.find('\x1f') == std::string::npos;
    if (simple) {
        if (auto matches = expand_simple_glob(matching_pattern)) {
            if (matches->empty()) {
                return finish_no_match();
            }
            return filter_matches(std::move(*matches));
        }
    }

    std::vector<std::string> matches = expand_path_pattern(parsed, glob_opts);
    if (matches.empty()) {
        return finish_no_match();
    }
    return filter_matches(std::move(matches));
}

template <typename T>
void ExpansionEngine::expand_range(T start, T end, std::vector<std::string>& result,
                                   long long stride, size_t numeric_width) {
    auto append_value = [&](T value) {
        std::string token;
        if constexpr (std::is_same_v<T, long long>) {
            token = std::to_string(value);
            if (token.size() < numeric_width) {
                (void)token.insert(value < 0 ? 1U : 0U, numeric_width - token.size(), '0');
            }
        } else if constexpr (std::is_same_v<T, wchar_t>) {
            append_utf8(token, static_cast<std::uint32_t>(value));
        } else if constexpr (std::is_same_v<T, char>) {
            token.assign(1, value);
        }
        result.push_back(std::move(token));
    };

    // compare the remaining distance with the step, so no value passes the limits of T.
    const long long magnitude = std::max(1LL, stride);
    if (start <= end) {
        for (long long i = start;; i += magnitude) {
            append_value(static_cast<T>(i));
            if (end - i < magnitude) {
                break;
            }
        }
    } else {
        for (long long i = start;; i -= magnitude) {
            append_value(static_cast<T>(i));
            if (i - end < magnitude) {
                break;
            }
        }
    }
}
