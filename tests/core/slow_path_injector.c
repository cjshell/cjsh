/*
  slow_path_injector.c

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

// Hold a directory scan or an executable check on a simulated WSL mount.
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

static const char* blocked_path;
static int block_access;
static int (*real_access)(const char*, int);
static int control;
static DIR* (*real_opendir)(const char*);

__attribute__((constructor)) static void prepare_scan(void) {
    const char* drive = getenv("CJSH_TEST_MOUNT");
    const char* file = getenv("CJSH_TEST_FILE");
    const char* descriptor = getenv("CJSH_TEST_CONTROL");
    if (drive && descriptor) {
        block_access = file != NULL;
        blocked_path = strdup(file ? file : drive);
        control = (int)strtol(descriptor, NULL, 10);
    }
    real_access = (int (*)(const char*, int))dlsym(RTLD_NEXT, "access");
    real_opendir = (DIR * (*)(const char*)) dlsym(RTLD_NEXT, "opendir");
}

FILE* setmntent(const char* file, const char* mode) {
    const char* mounts = getenv("CJSH_TEST_MOUNTS");
    return fopen(mounts ? mounts : file, mode);
}

static void block_if_selected(const char* name) {
    if (blocked_path && strcmp(name, blocked_path) == 0 &&
        send(control, "?", 1, MSG_NOSIGNAL) == 1) {
        char reply;
        if (read(control, &reply, 1) != 1) {
            _exit(125);
        }
    }
}

int access(const char* name, int type) {
    if (block_access && type == X_OK) {
        block_if_selected(name);
    }
    return real_access(name, type);
}

DIR* opendir(const char* name) {
    if (!block_access) {
        block_if_selected(name);
    }
    return real_opendir(name);
}
#endif
