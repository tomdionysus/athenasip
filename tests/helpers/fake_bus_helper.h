//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "events/cluster_bus.h"

namespace athenasip {

// Several nodes on one bus, on one thread. Two nodes hear each other while they are up and on the same side.
class FakeBus {
 public:
  class Node : public events::ClusterBus {
   public:
    Node(FakeBus& bus, std::string id) : _bus(bus), _id(std::move(id)) {}

    std::string node_id() const override { return _id; }
    plugins::Status state() const override {
      return _bus._founded ? plugins::Status::success() : plugins::Status::failure("not founded", plugins::Reason::not_founded);
    }

    plugins::Status publish(Lane lane, std::string topic, std::string message) override {
      for (auto& node : _bus._nodes) {
        if (node.get() == this || _bus._reach(*this, *node)) node->_hear(lane, _id, topic, message);
      }
      return plugins::Status::success();
    }

    void send(std::string to, Lane lane, std::string topic, std::string message) override {
      for (auto& node : _bus._nodes) {
        if (node->_id == to && _bus._reach(*this, *node)) node->_hear(lane, _id, topic, message);
      }
    }

    std::uint64_t subscribe(Lane lane, std::string prefix, Heard heard) override {
      _subscribers[++_last] = {lane, std::move(prefix), std::move(heard)};
      return _last;
    }
    void unsubscribe(std::uint64_t subscription) override { _subscribers.erase(subscription); }

    std::uint64_t watch(Membership changed) override {
      _watchers[++_last] = changed;
      const auto watcher = _last;
      for (auto& node : _bus._nodes) {
        if (_bus._reach(*this, *node)) changed(node->_id, true);
      }
      return watcher;
    }
    void unwatch(std::uint64_t watcher) override { _watchers.erase(watcher); }

    std::size_t subscribers() const { return _subscribers.size() + _watchers.size(); }

   private:
    friend class FakeBus;

    struct Subscriber {
      Lane lane = Lane::ordered;
      std::string prefix;
      Heard heard;
    };

    void _hear(Lane lane, const std::string& origin, const std::string& topic, const std::string& message) {
      const auto subscribers = _subscribers;
      for (const auto& [id, each] : subscribers) {
        if (each.lane == lane && topic.starts_with(each.prefix)) each.heard(origin, topic, message);
      }
    }

    void _tell(const std::string& node, bool present) {
      const auto watchers = _watchers;
      for (const auto& [id, changed] : watchers) changed(node, present);
    }

    FakeBus& _bus;
    std::string _id;
    int _side = 0;
    std::uint64_t _last = 0;
    std::map<std::uint64_t, Subscriber> _subscribers;
    std::map<std::uint64_t, Membership> _watchers;
  };

  explicit FakeBus(std::size_t nodes, bool founded = true) : _founded(founded) {
    for (std::size_t i = 0; i < nodes; ++i) _nodes.push_back(std::make_shared<Node>(*this, "node-" + std::string(1, static_cast<char>('a' + i))));
  }

  std::shared_ptr<Node> node(std::size_t index) { return _nodes.at(index); }

  void found() {
    _change([this] { _founded = true; });
  }

  // Puts one node on a side of its own, or back.
  void cut(std::size_t index) {
    _change([this, index] { _nodes.at(index)->_side = static_cast<int>(index) + 1; });
  }
  void rejoin(std::size_t index) {
    _change([this, index] { _nodes.at(index)->_side = 0; });
  }

 private:
  bool _reach(const Node& a, const Node& b) const { return &a != &b && _founded && a._side == b._side; }

  void _change(const std::function<void()>& change) {
    std::map<std::pair<std::size_t, std::size_t>, bool> before;
    for (std::size_t i = 0; i < _nodes.size(); ++i) {
      for (std::size_t j = 0; j < _nodes.size(); ++j) before[{i, j}] = _reach(*_nodes[i], *_nodes[j]);
    }
    change();
    for (const auto& [pair, reached] : before) {
      const bool reaches = _reach(*_nodes[pair.first], *_nodes[pair.second]);
      if (reaches != reached) _nodes[pair.first]->_tell(_nodes[pair.second]->_id, reaches);
    }
  }

  bool _founded;
  std::vector<std::shared_ptr<Node>> _nodes;
};

}  // namespace athenasip
