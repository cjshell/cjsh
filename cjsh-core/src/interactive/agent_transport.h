/*
  agent_transport.h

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

#ifndef CJSH_CORE_SRC_INTERACTIVE_AGENT_TRANSPORT_H
#define CJSH_CORE_SRC_INTERACTIVE_AGENT_TRANSPORT_H

#include <sys/types.h>
#include <atomic>
#include <cstddef>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace agent_session {

constexpr size_t max_frame = 4 * 1024 * 1024;

class Transport {
   public:
    using Receiver = std::function<bool(std::string_view)>;
    ~Transport() {
        stop();
    }
    bool start(const std::vector<std::string>& command, Receiver receive);
    bool send(const std::string& frame);
    void terminate_group(bool force = false) const;
    void stop();
    bool owns(pid_t child) const {
        return pid_ == child;
    }

   private:
    void run(const Receiver& receive);
    void wake() const;
    static void close_in_subshell();
    pid_t pid_{-1};
    int input_{-1};
    int output_{-1};
    int errors_{-1};
    int wake_pipe_[2]{-1, -1};
    std::thread worker_;
    std::atomic<bool> stopping_{false};
    std::mutex mutex_;
    std::string pending_;
};

}  // namespace agent_session
#endif
