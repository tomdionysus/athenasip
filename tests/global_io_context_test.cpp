//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include "global_io_context.h"

#include <gtest/gtest.h>

#include <future>

using athenasip::detail::IoThread;
using athenasip::detail::IoThreadStop;

TEST(IoThreadTest, StopEndsTheThreadWithATimerStillPending) {
  IoThread thread;
  boost::asio::steady_timer timer(thread.context(), std::chrono::hours(1));
  timer.async_wait([](const boost::system::error_code&) {});

  thread.stop();
  EXPECT_TRUE(thread.context().stopped());
  thread.stop();
}

// main() hands a clock of its own to what runs on the thread: no handler may still be running when the clock goes.
TEST(IoThreadTest, AScopeWaitsForTheRunningHandlerAndRunsNoneAfter) {
  IoThread thread;
  bool finished = false;
  bool later = false;
  {
    const IoThreadStop stopped(thread);
    std::promise<void> started;
    boost::asio::post(thread.context(), [&]() {
      started.set_value();
      while (!thread.context().stopped()) std::this_thread::yield();
      finished = true;
    });
    started.get_future().wait();
  }
  EXPECT_TRUE(finished);

  boost::asio::post(thread.context(), [&]() { later = true; });
  EXPECT_FALSE(later);
}
