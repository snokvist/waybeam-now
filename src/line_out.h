// SPDX-License-Identifier: GPL-2.0-or-later
// The link's event lines, written by a thread of their own. The main thread
// prints most of them and also delivers the video, so a reader that stops
// (a hung SSH session, a full pipe) must cost lines, never video. Asking the
// fd first is not enough: a terminal can report room for less than a line,
// and the write then blocks half way.
//
// print() never waits for the reader: kLines wait at most, and further lines
// are dropped. The destructor waits kCloseMs for the waiting lines, then
// leaves the thread behind (it owns its state) so a blocked write cannot hold
// the exit.
#pragma once

#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace now {

class LineOut {
 public:
  static constexpr size_t kLines = 64;
  static constexpr int kCloseMs = 500;

  explicit LineOut(int fd = STDOUT_FILENO) : st_(std::make_shared<State>()) {
    th_ = std::thread([st = st_, fd] { run(*st, fd); });
  }
  ~LineOut() {
    bool done;
    {
      std::unique_lock<std::mutex> lk(st_->mu);
      st_->stop = true;
      st_->cv.notify_all();
      done = st_->cv.wait_for(lk, std::chrono::milliseconds(kCloseMs), [this] { return st_->done; });
    }
    if (done) th_.join();
    else th_.detach();
  }
  LineOut(const LineOut&) = delete;
  LineOut& operator=(const LineOut&) = delete;

  // One whole line, its newline included. Any thread.
  __attribute__((format(printf, 2, 3))) void print(const char* fmt, ...) {
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    const int n = std::vsnprintf(nullptr, 0, fmt, ap);
    va_end(ap);
    std::string s(n > 0 ? size_t(n) : 0, '\0');
    if (n > 0) std::vsnprintf(s.data(), s.size() + 1, fmt, ap2);
    va_end(ap2);
    std::lock_guard<std::mutex> lk(st_->mu);
    if (st_->q.size() >= kLines) return;
    st_->q.push_back(std::move(s));
    st_->cv.notify_all();
  }

 private:
  struct State {
    std::mutex mu;
    std::condition_variable cv;
    std::deque<std::string> q;
    bool stop = false, done = false;
  };

  static void run(State& st, int fd) {
    std::unique_lock<std::mutex> lk(st.mu);
    for (;;) {
      st.cv.wait(lk, [&] { return st.stop || !st.q.empty(); });
      if (st.q.empty()) break;
      const std::string s = std::move(st.q.front());
      st.q.pop_front();
      lk.unlock();
      for (size_t at = 0; at < s.size();) {
        const ssize_t n = write(fd, s.data() + at, s.size() - at);
        if (n > 0) at += size_t(n);
        else if (n == 0 || errno != EINTR) break;  // the line is lost; the link runs on
      }
      lk.lock();
    }
    st.done = true;
    st.cv.notify_all();
  }

  std::shared_ptr<State> st_;
  std::thread th_;
};

}  // namespace now
