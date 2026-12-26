//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include <boost/asio/async_result.hpp>
#include <boost/asio/awaitable.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/this_coro.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>

namespace athenasip::datastores {

// One coroutine at a time for each record, in the order they asked: what reads a record and then writes it would lose
// a change made between the two. It orders this process only. A coroutine holds one turn at most, so none can wait for
// each other.
class Turns {
 public:
  // The record is the holder's until this is destroyed.
  class Turn {
   public:
    Turn(Turns& turns, std::string record) : _turns(&turns), _record(std::move(record)) {}
    Turn(Turn&& other) noexcept : _turns(std::exchange(other._turns, nullptr)), _record(std::move(other._record)) {}
    Turn(const Turn&) = delete;
    Turn& operator=(const Turn&) = delete;
    Turn& operator=(Turn&&) = delete;
    ~Turn() {
      if (_turns != nullptr) _turns->_release(_record);
    }

   private:
    Turns* _turns;
    std::string _record;
  };

  boost::asio::awaitable<Turn> take(std::string record) {
    const auto on = co_await boost::asio::this_coro::executor;
    co_await boost::asio::async_initiate<const boost::asio::use_awaitable_t<>&, void()>(
        [this, on, record](auto handler) {
          auto held = std::make_shared<decltype(handler)>(std::move(handler));
          _wait(record, [on, held] { boost::asio::post(on, [held] { std::move (*held)(); }); });
        },
        boost::asio::use_awaitable);
    co_return Turn(*this, std::move(record));
  }

 private:
  void _wait(const std::string& record, std::function<void()> go) {
    {
      std::lock_guard<std::mutex> lock(_mutex);
      const auto [waiting, free] = _taken.try_emplace(record);
      if (!free) {
        waiting->second.push_back(std::move(go));
        return;
      }
    }
    go();
  }

  void _release(const std::string& record) {
    std::function<void()> next;
    {
      std::lock_guard<std::mutex> lock(_mutex);
      const auto taken = _taken.find(record);
      if (taken->second.empty()) {
        _taken.erase(taken);
        return;
      }
      next = std::move(taken->second.front());
      taken->second.pop_front();
    }
    next();
  }

  std::mutex _mutex;

  // The records in someone's hands, and who waits for each.
  std::map<std::string, std::deque<std::function<void()>>> _taken;
};

}  // namespace athenasip::datastores
