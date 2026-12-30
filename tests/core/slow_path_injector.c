/*
  slow_path_injector.c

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

// Simulate a WSL mount. The test controls when the directory scan can finish.
#ifdef __linux__
#define _GNU_SOURCE

#include <dirent.h>
#include <dlfcn.h>
#include <mntent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static const char* mount_path;
static int control;
static DIR* (*real_opendir)(const char*);

__attribute__((constructor)) static void prepare_scan(void) {
    const char* drive = getenv("CJSH_TEST_MOUNT");
    const char* descriptor = getenv("CJSH_TEST_CONTROL");
    if (drive && descriptor) {
        mount_path = strdup(drive);
        control = (int)strtol(descriptor, NULL, 10);
    }
    real_opendir = (DIR * (*)(const char*)) dlsym(RTLD_NEXT, "opendir");
}

FILE* setmntent(const char* file, const char* mode) {
    const char* mounts = getenv("CJSH_TEST_MOUNTS");
    return fopen(mounts ? mounts : file, mode);
}

DIR* opendir(const char* name) {
    if (mount_path && strcmp(name, mount_path) == 0 && send(control, "?", 1, MSG_NOSIGNAL) == 1) {
        char reply;
        if (read(control, &reply, 1) != 1) {
            _exit(125);
        }
    }
    return real_opendir(name);
}
#endif
