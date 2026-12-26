//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "../plugins/plugin.h"

namespace athenasip::events {

// What the dannan driver needs of the cluster: messages to every member in reach, this node included, and word of who
// comes and goes. Callbacks may come on any thread, and none comes once unsubscribe or unwatch has returned;
// either may be called from inside a callback.
class ClusterBus {
 public:
  // ordered: at most once, in order from each node; a late message is dropped.
  // stream: in order from each node, and what was missed is sent again while the sender still holds it.
  enum class Lane { ordered, stream };

  using Heard = std::function<void(std::string origin, std::string topic, std::string message)>;
  using Membership = std::function<void(std::string node, bool present)>;

  virtual ~ClusterBus() = default;

  virtual std::string node_id() const = 0;
  virtual plugins::Status state() const = 0;

  // To the subscribers of the topic. A node in no founded cluster reaches its own.
  virtual plugins::Status publish(Lane lane, std::string topic, std::string message) = 0;

  // The same to one member's subscribers alone, whether or not word of what they subscribe to has come here yet.
  virtual void send(std::string node, Lane lane, std::string topic, std::string message) = 0;

  virtual std::uint64_t subscribe(Lane lane, std::string prefix, Heard heard) = 0;
  virtual void unsubscribe(std::uint64_t subscription) = 0;

  // Told of each other member that comes into reach, and of each that goes out of it; the ones in reach now first.
  virtual std::uint64_t watch(Membership changed) = 0;
  virtual void unwatch(std::uint64_t watcher) = 0;
};

}  // namespace athenasip::events
