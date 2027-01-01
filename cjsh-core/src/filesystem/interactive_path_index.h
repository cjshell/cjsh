/*
  interactive_path_index.h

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

#ifndef CJSH_CORE_SRC_FILESYSTEM_INTERACTIVE_PATH_INDEX_H
#define CJSH_CORE_SRC_FILESYSTEM_INTERACTIVE_PATH_INDEX_H

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "file_snapshot.h"
#include "remote_path_listings.h"

namespace cjsh_filesystem {

class InteractivePathIndex {
   public:
    bool ready() const {
        return names_ready_;
    }

    bool contains(std::string_view name) const {
        return find_name(name) != kInvalidNameIdx;
    }

    template <typename Match>
    void append_names(std::vector<std::string>& names, Match matches) const {
        for (const auto& entry : entries_) {
            const std::string_view name(name_buf_.data() + entry.name_offset, entry.name_len);
            if (matches(name)) {
                names.emplace_back(name);
            }
        }
    }

    template <typename IsExecutable>
    std::string resolve(const std::string& name, IsExecutable path_is_executable) const {
        std::string resolved;
        const std::uint32_t idx = find_name(name);
        const auto check_dir = [&](std::uint32_t dir_idx) -> bool {
            std::string candidate;
            const std::string& dir = dir_paths_[dir_idx];
            candidate.reserve(dir.size() + 1 + name.size());
            candidate.append(dir);
            if (!dir.empty() && dir.back() != '/') {
                candidate.push_back('/');
            }
            candidate.append(name);
            if (path_is_executable(candidate)) {
                resolved = std::move(candidate);
                return true;
            }
            return false;
        };
        // A directory can permit search without listing. Probe only those
        // directories and the ones that contain this name, in PATH order.
        auto unlisted = unlisted_.begin();
        const auto check_before = [&](std::uint32_t limit) {
            while (unlisted != unlisted_.end() && *unlisted < limit) {
                if (check_dir(*unlisted++)) {
                    return true;
                }
            }
            return false;
        };
        if (idx == kInvalidNameIdx) {
            (void)check_before(kInvalidNameIdx);
            return resolved;
        }
        const auto& entry = entries_[idx];
        if (!check_before(entry.first_dir) && !check_dir(entry.first_dir)) {
            for (std::uint32_t extra_idx = entry.extra_head; extra_idx != kInvalidNameIdx;
                 extra_idx = extra_dirs_[extra_idx].next) {
                const auto dir_idx = extra_dirs_[extra_idx].dir_idx;
                if (check_before(dir_idx) || check_dir(dir_idx)) {
                    return resolved;
                }
            }
            (void)check_before(kInvalidNameIdx);
        }
        return resolved;
    }

    void clear() {
        name_buf_.clear();
        entries_.clear();
        extra_dirs_.clear();
        hash_table_.clear();
        dir_paths_.clear();
        directories_.clear();
        names_ready_ = false;
        unlisted_.clear();
    }

    bool current() const {
        return std::all_of(directories_.begin(), directories_.end(), [&](const auto& entry) {
            return entry.second.can_reuse_cached_data(FileSnapshot::read(entry.first));
        });
    }

    void add_directory(const std::string& path, const RemotePathListings& remote) {
        if (dir_paths_.empty()) {
            name_buf_.reserve(32768);
            entries_.reserve(1536);
        }
        if (!visited_.insert(path).second) {
            return;
        }
        const auto idx = static_cast<std::uint32_t>(dir_paths_.size());
        dir_paths_.push_back(path);
        const auto insert = [&](std::string_view name) { insert_name(name, idx); };
        if (remote.includes(path)) {
            if (const auto* listing = remote.get(path)) {
                if (!listing->complete) {
                    unlisted_.push_back(idx);
                }
                for (const auto& name : listing->names) {
                    insert(name);
                }
            }
            return;
        }
        directories_.emplace_back(path, FileSnapshot::read(path));
        if (!read_directory_names(path, insert)) {
            unlisted_.push_back(idx);
        }
    }

    void finish() {
        visited_.clear();
        names_ready_ = true;
    }

   private:
    std::unordered_set<std::string> visited_;
    static constexpr std::uint32_t kInvalidNameIdx = UINT32_MAX;

    struct InteractiveNameEntry {
        std::uint32_t name_offset{0};
        std::uint32_t name_len{0};
        std::uint32_t first_dir{0};
        std::uint32_t extra_head{kInvalidNameIdx};
        std::uint64_t hash{0};
    };

    struct InteractiveExtraDir {
        std::uint32_t dir_idx{0};
        std::uint32_t next{kInvalidNameIdx};
    };

    static std::uint64_t hash_name(std::string_view s) {
        std::uint64_t h = 14695981039346656037ULL;
        for (unsigned char c : s) {
            h ^= static_cast<std::uint64_t>(c);
            h *= 1099511628211ULL;
        }
        return h;
    }

    std::uint32_t find_name(std::string_view name) const {
        if (hash_table_.empty()) {
            return kInvalidNameIdx;
        }
        const std::uint64_t h = hash_name(name);
        const std::size_t mask = hash_table_.size() - 1;
        std::size_t slot = static_cast<std::size_t>(h) & mask;
        while (true) {
            const std::uint32_t idx = hash_table_[slot];
            if (idx == kInvalidNameIdx) {
                return kInvalidNameIdx;
            }
            const auto& entry = entries_[idx];
            if (entry.hash == h && entry.name_len == name.size() &&
                std::memcmp(name_buf_.data() + entry.name_offset, name.data(), name.size()) == 0) {
                return idx;
            }
            slot = (slot + 1) & mask;
        }
    }

    void rehash(std::size_t new_size) {
        hash_table_.assign(new_size, kInvalidNameIdx);
        const std::size_t mask = new_size - 1;
        for (std::uint32_t idx = 0; idx < entries_.size(); ++idx) {
            std::size_t slot = static_cast<std::size_t>(entries_[idx].hash) & mask;
            while (hash_table_[slot] != kInvalidNameIdx) {
                slot = (slot + 1) & mask;
            }
            hash_table_[slot] = idx;
        }
    }

    void insert_name(std::string_view name, std::uint32_t dir_idx) {
        if (entries_.size() * 2 >= hash_table_.size()) {
            rehash(hash_table_.empty() ? 4096 : hash_table_.size() * 2);
        }
        const std::uint64_t h = hash_name(name);
        const std::size_t mask = hash_table_.size() - 1;
        std::size_t slot = static_cast<std::size_t>(h) & mask;
        while (true) {
            const std::uint32_t idx = hash_table_[slot];
            if (idx == kInvalidNameIdx) {
                const auto offset = static_cast<std::uint32_t>(name_buf_.size());
                name_buf_.insert(name_buf_.end(), name.begin(), name.end());
                const auto new_idx = static_cast<std::uint32_t>(entries_.size());
                entries_.push_back(
                    {offset, static_cast<std::uint32_t>(name.size()), dir_idx, kInvalidNameIdx, h});
                hash_table_[slot] = new_idx;
                return;
            }
            auto& entry = entries_[idx];
            if (entry.hash == h && entry.name_len == name.size() &&
                std::memcmp(name_buf_.data() + entry.name_offset, name.data(), name.size()) == 0) {
                // Append in PATH order so earlier directories win on lookup.
                if (entry.extra_head == kInvalidNameIdx) {
                    entry.extra_head = static_cast<std::uint32_t>(extra_dirs_.size());
                    extra_dirs_.push_back({dir_idx, kInvalidNameIdx});
                } else {
                    std::uint32_t cur = entry.extra_head;
                    while (extra_dirs_[cur].next != kInvalidNameIdx) {
                        cur = extra_dirs_[cur].next;
                    }
                    const auto next_idx = static_cast<std::uint32_t>(extra_dirs_.size());
                    extra_dirs_.push_back({dir_idx, kInvalidNameIdx});
                    extra_dirs_[cur].next = next_idx;
                }
                return;
            }
            slot = (slot + 1) & mask;
        }
    }

    std::vector<char> name_buf_;
    std::vector<InteractiveNameEntry> entries_;
    std::vector<InteractiveExtraDir> extra_dirs_;
    std::vector<std::uint32_t> hash_table_;
    std::vector<std::string> dir_paths_;
    std::vector<std::pair<std::string, FileSnapshot>> directories_;
    bool names_ready_{false};
    std::vector<std::uint32_t> unlisted_;
};

}  // namespace cjsh_filesystem

#endif
