//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include "dannan_event_system.h"

#include <boost/asio/post.hpp>
#include <boost/json.hpp>
#include <exception>
#include <utility>
#include <vector>

namespace athenasip::events {

namespace {

// Said between the nodes on the lane of the states, never to a subscriber: a node's will, and a request for the will
// and the states of the node it is sent to.
const std::string kWill = "$will";
const std::string kAsk = "$ask";

std::string serialise_will(const std::string& topic, const std::string& message) {
  return boost::json::serialize(boost::json::object{{"topic", topic}, {"message", message}});
}

}  // namespace

DannanEventSystem::DannanEventSystem(std::shared_ptr<loggers::Logger> logger, std::shared_ptr<ClusterBus> bus, plugins::Executor callbacks)
    : _logger(std::make_shared<loggers::LoggerScoped>("dannan_event_system", std::move(logger))),
      _bus(std::move(bus)),
      _strand(boost::asio::make_strand(std::move(callbacks))) {}

DannanEventSystem::~DannanEventSystem() { close(); }

std::string DannanEventSystem::name() const { return "dannan"; }

std::string DannanEventSystem::version() const { return "0.0.1"; }

void DannanEventSystem::connect(plugins::Executor on, plugins::StatusHandler handler) {
  const auto state = _bus->state();
  const bool alone = state.reason == plugins::Reason::not_founded;
  if (!state.ok && !alone) return _complete(std::move(on), std::move(handler), state);

  Message will;
  {
    std::lock_guard<std::mutex> lock(_mutex);
    if (_open) return _complete(std::move(on), std::move(handler), plugins::Status::success());
    _open = true;
    will = _will;
  }

  std::weak_ptr<DannanEventSystem> weak_self = weak_from_this();
  const auto heard = _bus->subscribe(ClusterBus::Lane::stream, "", [weak_self](std::string origin, std::string topic, std::string message) {
    if (auto self = weak_self.lock()) self->_on_state(origin, std::move(topic), std::move(message));
  });
  const auto watching = _bus->watch([weak_self](std::string node, bool present) {
    if (auto self = weak_self.lock()) self->_on_membership(node, present);
  });
  {
    std::lock_guard<std::mutex> lock(_mutex);
    _states_heard = heard;
    _watching = watching;
  }

  if (!will.topic.empty()) _bus->publish(ClusterBus::Lane::stream, kWill, serialise_will(will.topic, will.message));

  if (alone) {
    _logger->warn("The cluster is not founded: events reach this node only");
  } else {
    _logger->info("Connected");
  }
  _complete(std::move(on), std::move(handler), plugins::Status::success());
}

void DannanEventSystem::close() {
  std::vector<std::uint64_t> heard;
  std::uint64_t watching = 0;
  bool has_will = false;
  {
    std::lock_guard<std::mutex> lock(_mutex);
    if (!_open) return;
    _open = false;
    heard.push_back(_states_heard);
    for (const auto& [subscription, on_bus] : _subscriptions) heard.push_back(on_bus);
    _subscriptions.clear();
    watching = _watching;
    has_will = !_will.topic.empty();
  }

  // A node that says goodbye has not vanished.
  if (has_will) _bus->publish(ClusterBus::Lane::stream, kWill, "");

  _bus->unwatch(watching);
  for (const auto on_bus : heard) _bus->unsubscribe(on_bus);
  _logger->info("Closed");
}

bool DannanEventSystem::is_connected() const {
  {
    std::lock_guard<std::mutex> lock(_mutex);
    if (!_open) return false;
  }
  return _bus->state().ok;
}

plugins::Status DannanEventSystem::_send(ClusterBus::Lane lane, const std::string& topic, std::string message) {
  if (!TopicFilter::is_valid_topic(topic) || topic.starts_with('$')) return plugins::Status::failure("Publish rejected for invalid event topic: " + topic);
  {
    std::lock_guard<std::mutex> lock(_mutex);
    if (!_open) return plugins::Status::failure("Publish rejected while closed: " + topic);
    if (lane == ClusterBus::Lane::stream) _own_states[topic] = message;
  }
  return _bus->publish(lane, topic, std::move(message));
}

void DannanEventSystem::publish(std::string event_name, std::string message) {
  const auto status = _send(ClusterBus::Lane::ordered, event_name, std::move(message));
  if (!status.ok) _logger->error(status.error);
}

void DannanEventSystem::publish(plugins::Executor on, std::string event_name, std::string message, plugins::StatusHandler handler) {
  _complete(std::move(on), std::move(handler), _send(ClusterBus::Lane::ordered, event_name, std::move(message)));
}

void DannanEventSystem::publish_state(std::string event_name, std::string message) {
  const auto status = _send(ClusterBus::Lane::stream, event_name, std::move(message));
  if (!status.ok) _logger->error(status.error);
}

void DannanEventSystem::will_set(std::string event_name, std::string message) {
  std::lock_guard<std::mutex> lock(_mutex);
  if (!_open) _will = Message{std::move(event_name), std::move(message)};
}

void DannanEventSystem::subscribe(plugins::Executor on, std::string event_name, Subscription::EventCallbackFn event_callback,
                                  plugins::Handler<std::shared_ptr<Subscription>> handler) {
  using SubscriptionResult = plugins::Result<std::shared_ptr<Subscription>>;

  if (!TopicFilter::is_valid_filter(event_name)) {
    return _complete(std::move(on), std::move(handler), SubscriptionResult::failure("Subscribe rejected for invalid event filter: " + event_name));
  }

  auto subscription = std::make_shared<Subscription>(event_name, std::move(event_callback));
  std::weak_ptr<DannanEventSystem> weak_self = weak_from_this();
  std::weak_ptr<Subscription> weak_subscription = subscription;

  const auto on_bus = _bus->subscribe(ClusterBus::Lane::ordered, event_name.substr(0, event_name.find_first_of("+#")),
                                      [weak_self, weak_subscription](std::string, std::string topic, std::string message) {
                                        auto self = weak_self.lock();
                                        auto heard = weak_subscription.lock();
                                        if (!self || !heard || !TopicFilter::matches(heard->event_name, topic)) return;
                                        self->_deliver(heard, Message{std::move(topic), std::move(message)});
                                      });

  bool open = false;
  {
    std::lock_guard<std::mutex> lock(_mutex);
    open = _open;
    if (open) {
      _subscriptions.emplace(subscription, on_bus);
      for (const auto& [topic, message] : _states) {
        if (TopicFilter::matches(subscription->event_name, topic)) _deliver(subscription, Message{topic, message});
      }
    }
  }
  if (!open) {
    _bus->unsubscribe(on_bus);
    return _complete(std::move(on), std::move(handler), SubscriptionResult::failure("Subscribe rejected while closed: " + event_name));
  }

  _complete(std::move(on), std::move(handler), SubscriptionResult::success(std::move(subscription)));
}

void DannanEventSystem::unsubscribe(plugins::Executor on, std::shared_ptr<Subscription> subscription, plugins::StatusHandler handler) {
  if (!subscription) return _complete(std::move(on), std::move(handler), plugins::Status::failure("unsubscribe: no subscription"));

  std::uint64_t on_bus = 0;
  bool found = false;
  {
    std::lock_guard<std::mutex> lock(_mutex);
    const auto held = _subscriptions.find(subscription);
    if (held != _subscriptions.end()) {
      found = true;
      on_bus = held->second;
      _subscriptions.erase(held);
    }
  }
  if (found) _bus->unsubscribe(on_bus);
  _complete(std::move(on), std::move(handler), plugins::Status::success());
}

void DannanEventSystem::unsubscribe_all(plugins::Executor on, plugins::StatusHandler handler) {
  std::map<std::shared_ptr<Subscription>, std::uint64_t> all;
  {
    std::lock_guard<std::mutex> lock(_mutex);
    all.swap(_subscriptions);
  }
  for (const auto& [subscription, on_bus] : all) _bus->unsubscribe(on_bus);
  _complete(std::move(on), std::move(handler), plugins::Status::success());
}

void DannanEventSystem::_on_state(const std::string& origin, std::string topic, std::string message) {
  if (topic == kAsk) return _answer(origin);

  std::lock_guard<std::mutex> lock(_mutex);
  if (!_open) return;
  if (topic != kWill) return _state_keep(Message{std::move(topic), std::move(message)});
  if (origin == _bus->node_id()) return;

  _wills.erase(origin);
  if (message.empty()) return;

  boost::system::error_code broken;
  const auto parsed = boost::json::parse(message, broken);
  const auto* will = broken ? nullptr : parsed.if_object();
  const auto* about = will ? will->if_contains("topic") : nullptr;
  const auto* says = will ? will->if_contains("message") : nullptr;
  if (!about || !about->is_string() || !says || !says->is_string()) {
    _logger->warn("A will from " + origin + " cannot be read");
    return;
  }
  _wills[origin] = Message{std::string(about->as_string()), std::string(says->as_string())};
}

void DannanEventSystem::_on_membership(const std::string& node, bool present) {
  // A member is in reach before its event system listens, so each asks for what it lacks once it can hear the answer.
  if (present) return _bus->send(node, ClusterBus::Lane::stream, kAsk, "");

  // Every node that sees it gone says so to its own subscribers, so none of them hears it twice.
  std::lock_guard<std::mutex> lock(_mutex);
  if (!_open) return;
  const auto left = _wills.find(node);
  if (left == _wills.end()) return;
  auto last = std::move(left->second);
  _wills.erase(left);
  _state_keep(std::move(last));
}

void DannanEventSystem::_answer(const std::string& node) {
  std::map<std::string, std::string> own;
  Message will;
  {
    std::lock_guard<std::mutex> lock(_mutex);
    if (!_open) return;
    own = _own_states;
    will = _will;
  }

  if (!will.topic.empty()) _bus->send(node, ClusterBus::Lane::stream, kWill, serialise_will(will.topic, will.message));
  for (auto& [topic, message] : own) _bus->send(node, ClusterBus::Lane::stream, topic, std::move(message));
}

void DannanEventSystem::_state_keep(Message state) {
  _states[state.topic] = state.message;
  for (const auto& [subscription, on_bus] : _subscriptions) {
    if (TopicFilter::matches(subscription->event_name, state.topic)) _deliver(subscription, state);
  }
}

void DannanEventSystem::_deliver(const std::shared_ptr<Subscription>& subscription, Message message) {
  boost::asio::post(_strand, [self = shared_from_this(), subscription, message = std::move(message)]() {
    {
      std::lock_guard<std::mutex> lock(self->_mutex);
      if (!self->_subscriptions.contains(subscription)) return;
    }
    try {
      subscription->callback(message.topic, message.message);
    } catch (const std::exception& e) {
      self->_logger->error(std::string("subscription callback failed: ") + e.what());
    } catch (...) {
      self->_logger->error("subscription callback failed: unknown exception");
    }
  });
}

}  // namespace athenasip::events
