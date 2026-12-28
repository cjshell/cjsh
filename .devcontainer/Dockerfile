# Dockerfile
#
# This file is part of cjsh, CJ's Shell
#
# MIT License
#
# Copyright (c) 2026 Caden Finley
#
# Permission is hereby granted, free of charge, to any person obtaining a copy
# of this software and associated documentation files (the "Software"), to deal
# in the Software without restriction, including without limitation the rights
# to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
# copies of the Software, and to permit persons to whom the Software is
# furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in all
# copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
# AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
# OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
# SOFTWARE.

FROM ubuntu:24.04

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
        bash \
        binutils \
        build-essential \
        ca-certificates \
        ccache \
        clang \
        cmake \
        curl \
        dash \
        file \
        git \
        gnupg \
        ksh \
        libclang-rt-dev \
        libncurses-dev \
        locales \
        ninja-build \
        pkg-config \
        procps \
        python3 \
        python3-pip \
        python3-venv \
        sudo \
        tmux && \
    locale-gen en_US.UTF-8 && \
    curl -fsSL https://apt.llvm.org/llvm-snapshot.gpg.key -o /tmp/llvm.asc && \
    fingerprint="$(gpg --show-keys --with-colons /tmp/llvm.asc | awk -F: '$1=="fpr" {print $10; exit}')" && \
    test "$fingerprint" = "6084F3CF814B57C1CF12EFD515CF4D18AF4F7421" && \
    install -d -m 755 /etc/apt/keyrings && \
    install -m 644 /tmp/llvm.asc /etc/apt/keyrings/llvm.asc && \
    rm -f /tmp/llvm.asc && \
    echo 'deb [signed-by=/etc/apt/keyrings/llvm.asc] https://apt.llvm.org/noble/ llvm-toolchain-noble-23 main' \
        > /etc/apt/sources.list.d/llvm-23.list && \
    apt-get update && \
    apt-get install -y --no-install-recommends \
        clang-format-23 \
        clang-tidy-23 \
        clangd-23 && \
    for tool in clang-format-23 clang-tidy-23; do \
        "$tool" --version | grep -E 'version 23\.'; \
    done && \
    ln -sf /usr/bin/clang-format-23 /usr/local/bin/clang-format && \
    ln -sf /usr/bin/clang-tidy-23 /usr/local/bin/clang-tidy && \
    ln -sf /usr/bin/clangd-23 /usr/local/bin/clangd && \
    echo 'ubuntu ALL=(ALL) NOPASSWD:ALL' > /etc/sudoers.d/ubuntu && \
    chmod 0440 /etc/sudoers.d/ubuntu && \
    rm -rf /var/lib/apt/lists/*

ENV LANG=en_US.UTF-8 \
    LC_ALL=en_US.UTF-8

USER ubuntu
