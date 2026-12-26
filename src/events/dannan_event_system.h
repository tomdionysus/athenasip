//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/strand.hpp>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>

#include "../loggers/logger.h"
#include "../loggers/logger_scoped.h"
#include "cluster_bus.h"
#include "event_system.h"

namespace athenasip::events {

// The event system over the nodes themselves, with no broker (TODO/2026-12-26-cluster-store.md, "The event system").
// Retained state and wills are held in the memory of every node that heard them.
class DannanEventSystem : public EventSystem, public std::enable_shared_from_this<DannanEventSystem> {
 public:
  DannanEventSystem(std::shared_ptr<loggers::Logger> logger, std::shared_ptr<ClusterBus> bus, plugins::Executor callbacks);
  ~DannanEventSystem() override;

  std::string name() const override;
  std::string version() const override;

  void connect(plugins::Executor on, plugins::StatusHandler handler) override;
  void close() override;
  bool is_connected() const override;

  void publish(std::string event_name, std::string message) override;
  void publish(plugins::Executor on, std::string event_name, std::string message, plugins::StatusHandler handler) override;
  void publish_state(std::string event_name, std::string message) override;
  void will_set(std::string event_name, std::string message) override;

  void subscribe(plugins::Executor on, std::string event_name, Subscription::EventCallbackFn event_callback,
                 plugins::Handler<std::shared_ptr<Subscription>> handler) override;
  void unsubscribe(plugins::Executor on, std::shared_ptr<Subscription> subscription, plugins::StatusHandler handler) override;
  void unsubscribe_all(plugins::Executor on, plugins::StatusHandler handler) override;

 private:
  struct Message {
    std::string topic;
    std::string message;
  };

  plugins::Status _send(ClusterBus::Lane lane, const std::string& topic, std::string message);
  void _on_state(const std::string& origin, std::string topic, std::string message);
  void _on_membership(const std::string& node, bool present);
  void _answer(const std::string& node);

  // With _mutex held.
  void _state_keep(Message state);

  // Calls the subscriber on the strand, if it is still one.
  void _deliver(const std::shared_ptr<Subscription>& subscription, Message message);

  std::shared_ptr<loggers::Logger> _logger;
  std::shared_ptr<ClusterBus> _bus;
  boost::asio::strand<plugins::Executor> _strand;

  mutable std::mutex _mutex;
  bool _open = false;
  std::uint64_t _states_heard = 0;
  std::uint64_t _watching = 0;

  // Each subscriber with its subscription on the bus.
  std::map<std::shared_ptr<Subscription>, std::uint64_t> _subscriptions;

  // The last message of each state topic, whoever sent it; and what this node itself sent, for a member that comes.
  std::map<std::string, std::string> _states;
  std::map<std::string, std::string> _own_states;

  // What each other node asked to have said if it vanishes, and what this one asks.
  std::map<std::string, Message> _wills;
  Message _will;
};

}  // namespace athenasip::events
