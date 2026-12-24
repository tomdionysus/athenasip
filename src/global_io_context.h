//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include <boost/asio.hpp>
#include <thread>

namespace athenasip::detail {

// An io_context and the one thread that runs it.
class IoThread {
 public:
  IoThread() : _work(boost::asio::make_work_guard(_io)), _thread([this]() { _io.run(); }) {}
  ~IoThread() { stop(); }

  IoThread(const IoThread&) = delete;
  IoThread& operator=(const IoThread&) = delete;

  boost::asio::io_context& context() { return _io; }

  // Returns once the thread has ended: nothing on the context runs after it. Not from a handler of its own.
  void stop() {
    _work.reset();

    // Pending timers also keep run() going (a registration expiry may be an hour out), so
    // stop the context rather than wait for them.
    _io.stop();

    if (_thread.joinable()) _thread.join();
  }

 private:
  boost::asio::io_context _io;
  // Keeps run() from returning when idle.
  boost::asio::executor_work_guard<boost::asio::io_context::executor_type> _work;
  std::thread _thread;
};

// The process-wide one, run for the life of the process.
inline IoThread& global_io_thread() {
  static IoThread thread;
  return thread;
}

inline boost::asio::io_context& get_global_io_context() { return global_io_thread().context(); }

// Stops an IoThread at the end of a scope, before what was declared ahead of it, and its handlers use, goes.
class IoThreadStop {
 public:
  explicit IoThreadStop(IoThread& thread) : _io_thread(thread) {}
  ~IoThreadStop() { _io_thread.stop(); }

  IoThreadStop(const IoThreadStop&) = delete;
  IoThreadStop& operator=(const IoThreadStop&) = delete;

 private:
  IoThread& _io_thread;
};

}  // namespace athenasip::detail
