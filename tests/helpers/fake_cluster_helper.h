//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include <algorithm>
#include <boost/asio/post.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "datastores/cluster_store.h"

// A cluster in one process, for the tests of what is written over ClusterStore. Every node holds a copy of its own; cut()
// parts the nodes into sides that do not hear each other, and join() lets them meet and merge. The cluster outlives the
// nodes it hands out.
class FakeCluster {
 public:
  using Clock = std::chrono::steady_clock;
  using ClusterStore = athenasip::datastores::ClusterStore;
  using Reason = athenasip::plugins::Reason;
  using Status = athenasip::plugins::Status;

  class Node : public ClusterStore {
   public:
    Node(FakeCluster& cluster, std::size_t index) : _cluster(cluster), _index(index) {}

    void commit(athenasip::plugins::Executor on, std::vector<Write> writes, athenasip::plugins::StatusHandler handler) override {
      _answer(on, std::move(handler), _cluster._commit(_index, writes));
    }
    void read(athenasip::plugins::Executor on, std::string space, std::string key, athenasip::plugins::Handler<std::optional<std::string>> handler) override {
      _answer(on, std::move(handler), _cluster._read(_index, space, key));
    }
    void walk(athenasip::plugins::Executor on, std::string space, std::string prefix, std::string after, std::size_t limit,
              athenasip::plugins::Handler<Page> handler) override {
      _answer(on, std::move(handler), _cluster._walk(_index, space, prefix, after, limit));
    }
    void decide(athenasip::plugins::Executor on, Write write, std::optional<std::string> expected, athenasip::plugins::Handler<bool> handler) override {
      _answer(on, std::move(handler), _cluster._decide(_index, write, expected));
    }
    void lease(athenasip::plugins::Executor on, std::string name, std::string holder, std::uint32_t seconds,
               athenasip::plugins::Handler<bool> handler) override {
      _answer(on, std::move(handler), _cluster._lease(_index, name, holder, seconds));
    }
    Status state() const override { return _cluster._state(); }
    void on_state(athenasip::plugins::Executor on, std::function<void(Status)> changed) override { _cluster._listen(on, std::move(changed)); }

   private:
    template <typename Handler, typename Answer>
    static void _answer(const athenasip::plugins::Executor& on, Handler handler, Answer answer) {
      boost::asio::post(on, [handler = std::move(handler), answer = std::move(answer)]() mutable { handler(std::move(answer)); });
    }

    FakeCluster& _cluster;
    std::size_t _index;
  };

  FakeCluster(std::size_t nodes, std::function<Clock::time_point()> now, bool founded = true) : _now(std::move(now)), _founded(founded), _copies(nodes) {
    for (std::size_t i = 0; i < nodes; ++i) {
      _nodes.push_back(std::make_shared<Node>(*this, i));
      _sides.push_back(0);
    }
  }

  std::shared_ptr<ClusterStore> node(std::size_t index) { return _nodes.at(index); }

  void found() {
    std::vector<std::pair<athenasip::plugins::Executor, std::function<void(Status)>>> listeners;
    {
      std::lock_guard<std::mutex> lock(_mutex);
      if (std::exchange(_founded, true)) return;
      listeners = _listeners;
    }
    for (const auto& [on, changed] : listeners) boost::asio::post(on, [changed = changed]() { changed(Status::success()); });
  }

  // These nodes, together until now, hear each other and nobody else from here on. The others stay as they are.
  void cut(const std::vector<std::size_t>& away) {
    std::lock_guard<std::mutex> lock(_mutex);
    ++_last_side;
    for (const auto index : away) _sides.at(index) = _last_side;
  }

  void join() {
    std::lock_guard<std::mutex> lock(_mutex);
    for (auto& side : _sides) side = 0;
    Copy merged;
    for (const auto& copy : _copies) {
      for (const auto& [at, held] : copy) _later(merged, at, held);
    }
    for (auto& copy : _copies) copy = merged;
  }

  // Leases are refused for this long, as after a founding again without the old holders' consent.
  void lease_wait(std::chrono::seconds wait) {
    std::lock_guard<std::mutex> lock(_mutex);
    _leases_from = _now() + wait;
  }

 private:
  // A deletion is kept, as a value that is not there, so an older write met later does not bring the key back.
  struct Held {
    std::optional<std::string> value;
    std::optional<Clock::time_point> ends;
    std::uint64_t written = 0;
  };
  using At = std::pair<std::string, std::string>;
  using Copy = std::map<At, Held>;

  static constexpr const char* kLeases = "\x01leases";

  static void _later(Copy& copy, const At& at, const Held& held) {
    auto& now = copy[at];
    if (now.written > 0 && ClusterStore::removal_is_final(at.first) && now.value.has_value() != held.value.has_value()) {
      if (!held.value) now = held;
      return;
    }
    if (held.written > now.written) now = held;
  }

  Status _state() {
    std::lock_guard<std::mutex> lock(_mutex);
    return _founded ? Status::success() : _not_founded<Status>();
  }

  void _listen(athenasip::plugins::Executor on, std::function<void(Status)> changed) {
    std::lock_guard<std::mutex> lock(_mutex);
    _listeners.emplace_back(std::move(on), std::move(changed));
  }

  template <typename Answer>
  static Answer _not_founded() {
    return Answer::failure("the cluster has not been founded", Reason::not_founded);
  }

  std::vector<std::size_t> _reach(std::size_t index) const {
    std::vector<std::size_t> found;
    for (std::size_t i = 0; i < _sides.size(); ++i) {
      if (_sides[i] == _sides[index]) found.push_back(i);
    }
    return found;
  }

  bool _majority(std::size_t index) const { return _reach(index).size() * 2 > _copies.size(); }

  void _write(std::size_t index, const At& at, std::optional<std::string> value, std::uint32_t seconds) {
    Held held;
    held.value = std::move(value);
    if (seconds > 0) held.ends = _now() + std::chrono::seconds(seconds);
    held.written = ++_writes;
    for (const auto i : _reach(index)) _later(_copies[i], at, held);
  }

  std::optional<std::string> _value(const Held& held) const { return held.ends && *held.ends <= _now() ? std::nullopt : held.value; }

  // What this node knows. Nodes only part from being together, so those of one side always know the same.
  std::optional<std::string> _known(std::size_t index, const At& at) const {
    const auto found = _copies[index].find(at);
    return found == _copies[index].end() ? std::nullopt : _value(found->second);
  }

  bool _removed_for_good(std::size_t index, const At& at) const {
    const auto found = _copies[index].find(at);
    return ClusterStore::removal_is_final(at.first) && found != _copies[index].end() && !found->second.value;
  }

  Status _commit(std::size_t index, const std::vector<ClusterStore::Write>& writes) {
    std::lock_guard<std::mutex> lock(_mutex);
    if (!_founded) return _not_founded<Status>();
    for (const auto& write : writes) {
      if (write.value && _removed_for_good(index, {write.space, write.key})) return Status::failure("a removed key is never written again in this space");
    }
    for (const auto& write : writes) _write(index, {write.space, write.key}, write.value, write.seconds);
    return Status::success();
  }

  athenasip::plugins::Result<std::optional<std::string>> _read(std::size_t index, const std::string& space, const std::string& key) {
    using Answer = athenasip::plugins::Result<std::optional<std::string>>;
    std::lock_guard<std::mutex> lock(_mutex);
    return _founded ? Answer::success(_known(index, {space, key})) : _not_founded<Answer>();
  }

  athenasip::plugins::Result<ClusterStore::Page> _walk(std::size_t index, const std::string& space, const std::string& prefix, const std::string& after,
                                                       std::size_t limit) {
    using Answer = athenasip::plugins::Result<ClusterStore::Page>;
    std::lock_guard<std::mutex> lock(_mutex);
    if (!_founded) return _not_founded<Answer>();

    ClusterStore::Page page;
    const auto& copy = _copies[index];
    for (auto it = copy.lower_bound({space, std::max(prefix, after)}); it != copy.end(); ++it) {
      const auto& [at, held] = *it;
      if (at.first != space || at.second.compare(0, prefix.size(), prefix) != 0) break;
      if (!after.empty() && at.second <= after) continue;
      auto value = _value(held);
      if (!value) continue;
      if (page.entries.size() == limit) {
        if (!page.entries.empty()) page.next = page.entries.back().key;
        break;
      }
      page.entries.push_back({at.second, std::move(*value)});
    }
    return Answer::success(std::move(page));
  }

  athenasip::plugins::Result<bool> _decide(std::size_t index, const ClusterStore::Write& write, const std::optional<std::string>& expected) {
    using Answer = athenasip::plugins::Result<bool>;
    std::lock_guard<std::mutex> lock(_mutex);
    if (!_founded) return _not_founded<Answer>();
    if (!_majority(index)) return Answer::failure("too few nodes are in reach to decide", Reason::no_majority);

    const At at{write.space, write.key};
    if (_known(index, at) != expected) return Answer::success(false);
    _write(index, at, write.value, write.seconds);
    return Answer::success(true);
  }

  athenasip::plugins::Result<bool> _lease(std::size_t index, const std::string& name, const std::string& holder, std::uint32_t seconds) {
    using Answer = athenasip::plugins::Result<bool>;
    std::lock_guard<std::mutex> lock(_mutex);
    if (!_founded) return _not_founded<Answer>();
    if (!_majority(index)) return Answer::failure("too few nodes are in reach to decide", Reason::no_majority);
    if (const auto now = _now(); now < _leases_from) {
      return Answer::failure("no lease is given yet", Reason::lease_wait, std::chrono::duration_cast<std::chrono::milliseconds>(_leases_from - now));
    }

    const At at{kLeases, name};
    const auto held = _known(index, at);
    if (held && *held != holder) return Answer::success(false);
    _write(index, at, holder, seconds);
    return Answer::success(true);
  }

  std::function<Clock::time_point()> _now;
  mutable std::mutex _mutex;
  bool _founded;
  std::vector<Copy> _copies;
  std::vector<std::size_t> _sides;
  std::size_t _last_side = 0;
  std::uint64_t _writes = 0;
  Clock::time_point _leases_from{};
  std::vector<std::shared_ptr<Node>> _nodes;
  std::vector<std::pair<athenasip::plugins::Executor, std::function<void(Status)>>> _listeners;
};
