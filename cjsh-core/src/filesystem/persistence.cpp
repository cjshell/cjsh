/*
  persistence.cpp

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

#include "cjsh_filesystem.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <filesystem>
#include <system_error>

namespace cjsh_filesystem {

// A sticky directory protects entries that the user or root owns, even in /tmp.
ScopedFd open_storage_directory(const std::filesystem::path& path, DirectoryMode mode) {
    std::error_code error;
    auto absolute = std::filesystem::absolute(path, error);
    if (error || !absolute.is_absolute()) {
        return ScopedFd();
    }
#ifdef __APPLE__
    // macOS links these system directories to their counterparts under /private.
    const auto relative = absolute.relative_path();
    const auto first = relative.empty() ? relative : *relative.begin();
    if (first == "tmp" || first == "var" || first == "etc") {
        absolute = "/private" / absolute.relative_path();
    }
#endif
    constexpr int flags = O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW;
    ScopedFd directory(open("/", flags));
    struct stat info{};
    if (directory.get() < 0 || fstat(directory.get(), &info) != 0) {
        return ScopedFd();
    }
    for (const auto& part : absolute.relative_path()) {
        if (part.empty() || part == ".") {
            continue;
        }
        if (part == "..") {
            return ScopedFd();
        }
        int fd = openat(directory.get(), part.c_str(), flags);
        if (fd < 0 && errno == ENOENT && mode == DirectoryMode::Create &&
            (mkdirat(directory.get(), part.c_str(), 0700) == 0 || errno == EEXIST)) {
            fd = openat(directory.get(), part.c_str(), flags);
        }
        directory = ScopedFd(fd);
        if (fd < 0 || fstat(fd, &info) != 0 || (info.st_uid != geteuid() && info.st_uid != 0) ||
            ((info.st_mode & (S_IWGRP | S_IWOTH)) != 0 && (info.st_mode & S_ISVTX) == 0)) {
            return ScopedFd();
        }
    }
    if (mode != DirectoryMode::TemporaryRoot &&
        (info.st_uid != geteuid() || (info.st_mode & (S_IWGRP | S_IWOTH)) != 0)) {
        return ScopedFd();
    }
    if (faccessat(directory.get(), ".", W_OK | X_OK, 0) != 0) {
        return ScopedFd();
    }
    return directory;
}

ScopedFd open_storage_file(int directory, const std::filesystem::path& name, int flags,
                           bool private_only) {
    if (directory < 0 || name.empty() || name.has_parent_path()) {
        return ScopedFd();
    }
    flags |= O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC | O_NOCTTY;
    int fd = openat(directory, name.c_str(), flags | ((flags & O_CREAT) ? O_EXCL : 0), 0600);
    if (fd < 0 && errno == EEXIST && (flags & O_CREAT) != 0 && (flags & O_EXCL) == 0) {
        fd = openat(directory, name.c_str(), flags & ~O_CREAT);
    }
    ScopedFd file(fd);
    struct stat status{};
    if (fd < 0 || fstat(fd, &status) != 0 || !S_ISREG(status.st_mode) ||
        status.st_uid != geteuid() || (status.st_mode & (S_IWGRP | S_IWOTH)) != 0 ||
        (private_only && ((status.st_mode & 0077) != 0 || status.st_nlink != 1))) {
        return ScopedFd();
    }
    return file;
}

ScopedFd open_storage_path(std::filesystem::path& path, int flags, bool allow_alias) {
    // Keep the selected target so later operations use the same path.
    const auto mode = (flags & O_CREAT) != 0 ? DirectoryMode::Create : DirectoryMode::Existing;
    for (int links = 0; links <= 40; ++links) {
        const auto directory = open_storage_directory(path.parent_path(), mode);
        if (directory.get() < 0) {
            return ScopedFd();
        }
        const auto name = path.filename();
        struct stat info{};
        if (allow_alias &&
            fstatat(directory.get(), name.c_str(), &info, AT_SYMLINK_NOFOLLOW) == 0 &&
            S_ISLNK(info.st_mode)) {
            std::error_code error;
            const auto target = std::filesystem::read_symlink(path, error);
            if (error || info.st_uid != geteuid()) {
                return ScopedFd();
            }
            path = (path.parent_path() / target).lexically_normal();
            continue;
        }
        return open_storage_file(directory.get(), name, flags);
    }
    return ScopedFd();
}

}  // namespace cjsh_filesystem
