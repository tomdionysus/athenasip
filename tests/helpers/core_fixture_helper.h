//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include <cstdint>
#include <cstdlib>
#include <future>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "../mocks/connection_mock.h"
#include "../mocks/logger_mock.h"
#include "channel.h"
#include "core.h"
#include "datastores/memory_datastore.h"
#include "events/local_event_system.h"
#include "headers/uint_header.h"
#include "policy/lua_policy.h"
#include "sync_datastore_helper.h"
#include "sync_event_system_helper.h"
#include "timer_source.h"

// Lets work already handed to the global io_context finish: a closed socket's aborted read, and the hops it takes
// back to a strand.
inline void settle_detached(int rounds = 8) {
  for (int i = 0; i < rounds; ++i) {
    std::promise<void> done;
    boost::asio::post(athenasip::detail::get_global_io_context(), [&done]() { done.set_value(); });
    done.get_future().wait();
  }
}

// Stops a node as main() does on SIGTERM, for a test's teardown, and says whether it was then freed. A filed channel
// and the Core hold each other until it is closed, as do a server and the Core; `made` are channels the test opened,
// which a second flow to the same address may have pushed out of the registry. What still holds the node once the
// caller has dropped its own reference is a cycle: in a running node, memory never returned.
inline bool stop_node(std::shared_ptr<athenasip::Core>& core, const std::shared_ptr<athenasip::ManualTimerSource>& timers,
                      const std::vector<std::weak_ptr<athenasip::Channel>>& made = {}) {
  const auto drain = [&core]() {
    for (int i = 0; i < 32; ++i) core->call_on_strand([]() {});
  };

  drain();
  core->call_on_strand([&]() {
    core->transaction_end_all();
    core->channel_close_all();
    for (const auto& weak : made) {
      if (auto channel = weak.lock()) channel->close();
    }
  });
  core->server_stop_all();
  drain();

  // The clock stops, taking with it whatever the timers still pending hold.
  if (timers) timers->cancel_all();

  std::weak_ptr<athenasip::Core> stopped = core;
  core.reset();
  settle_detached();
  return stopped.expired();
}

// A Core with a memory datastore, a local event system and a manual clock, driven as a transport drives it:
// raw SIP in through a Channel, raw SIP out through the connection under it.
struct CoreFixture {
  std::shared_ptr<MockLogger> logger = std::make_shared<MockLogger>();
  std::shared_ptr<athenasip::Config> config;
  std::shared_ptr<athenasip::datastores::MemoryDatastore> datastore;

  // Blocking view for assertions: the datastore contract is async and a test is not on the Core strand.
  std::shared_ptr<SyncDatastore> store;
  std::shared_ptr<athenasip::events::LocalEventSystem> event_system;

  // Blocking view of the bus, for the same reason.
  std::shared_ptr<SyncEventSystem> bus;
  std::shared_ptr<athenasip::ManualTimerSource> timers = std::make_shared<athenasip::ManualTimerSource>();
  std::shared_ptr<athenasip::Core> core;

  explicit CoreFixture(std::shared_ptr<athenasip::datastores::MemoryDatastore> with = nullptr) {
    config = std::make_shared<athenasip::Config>(logger);
    config->sip_node_id = "test-node";

    datastore = with ? std::move(with) : std::make_shared<athenasip::datastores::MemoryDatastore>(logger, std::make_shared<athenasip::types::URL>("memory://"));
    store = std::make_shared<SyncDatastore>(datastore);
    store->connect();

    event_system = std::make_shared<athenasip::events::LocalEventSystem>(logger);
    bus = std::make_shared<SyncEventSystem>(event_system);
    bus->connect();

    core = std::make_shared<athenasip::Core>(logger, config, datastore, event_system);
    core->timer_source_set(timers);

    // ATHENA_TEST_POLICY=lua runs every test against the standard scripts instead of builtin://, which must give
    // the same answers (tests/policy/policy_equivalence_test.cpp runs the suite that way).
    if (lua_policy()) core->policy_register(std::make_shared<athenasip::policy::LuaPolicy>(logger, nullptr));
  }

  // Whether this run is against the standard scripts. What is the scripts' alone, such as conferencing
  // (docs/design/conferencing.md, decision 2), is proved under them and skipped under builtin://.
  static bool lua_policy() {
    const char* policy = std::getenv("ATHENA_TEST_POLICY");
    return policy != nullptr && std::string(policy) == "lua";
  }

  // Core's registries are strand-confined, so a test reaches them the way a server does.
  template <typename Fn>
  auto on_strand(Fn&& fn) {
    return core->call_on_strand(std::forward<Fn>(fn));
  }

  // A timer of Core's own reads those registries when it fires, so the clock is moved on the strand as well.
  void advance(std::chrono::milliseconds by) {
    on_strand([&]() { timers->advance(by); });
  }

  // Starts a handler-answered Core call on the strand and blocks for the answer.
  template <typename Start>
  athenasip::plugins::Status await_on_strand(Start start) {
    std::promise<athenasip::plugins::Status> promise;
    auto future = promise.get_future();

    core->post([&]() { start([&promise](athenasip::plugins::Status status) { promise.set_value(std::move(status)); }); });

    return future.get();
  }

  bool register_binding(const std::shared_ptr<athenasip::types::Subscriber>& subscriber, const std::shared_ptr<athenasip::types::SIPUri>& contact,
                        const std::shared_ptr<athenasip::Channel>& channel, std::uint32_t expires_seconds, const std::string& path = "") {
    return await_on_strand([&](athenasip::plugins::StatusHandler handler) {
             core->subscriber_register(subscriber, contact, channel, expires_seconds, path, std::move(handler));
           })
        .ok;
  }

  // An RFC 5626 outbound binding: the same, with the client's instance and this flow's reg-id.
  bool register_outbound(const std::shared_ptr<athenasip::types::Subscriber>& subscriber, const std::shared_ptr<athenasip::types::SIPUri>& contact,
                         const std::shared_ptr<athenasip::Channel>& channel, const std::string& instance, std::uint32_t reg_id) {
    return await_on_strand([&](athenasip::plugins::StatusHandler handler) {
             core->subscriber_register(subscriber, contact, channel, 3600, "", std::move(handler), instance, reg_id);
           })
        .ok;
  }

  bool unregister_binding(const std::shared_ptr<athenasip::types::Subscriber>& subscriber, const std::shared_ptr<athenasip::types::SIPUri>& contact,
                          const std::shared_ptr<athenasip::Channel>& channel) {
    return await_on_strand([&](athenasip::plugins::StatusHandler handler) { core->subscriber_unregister(subscriber, contact, channel, std::move(handler)); })
        .ok;
  }

  // A nonce as this node's challenge to `source` would carry it: nothing is stored for one (digest::nonce_mint).
  std::string mint_nonce(const std::shared_ptr<athenasip::types::Realm>& realm, const std::string& source = "192.0.2.10") {
    return athenasip::digest::nonce_mint(*realm, source);
  }

  std::shared_ptr<athenasip::Channel> make_channel(const std::string& remote_address, std::shared_ptr<MockConnection>* out = nullptr,
                                                   const std::string& transport = "udp", std::uint16_t remote_port = 5060) {
    auto connection = std::make_shared<MockConnection>(transport, remote_address, remote_port);
    if (out) *out = connection;

    auto channel = std::make_shared<athenasip::Channel>(logger, core, connection);
    on_strand([&channel]() { channel->start(); });
    _made.push_back(channel);
    return channel;
  }

  // Every channel this fixture made, closed with it: a second flow to the same address replaces the first in the
  // node's registry, so channel_close_all no longer finds it.
  std::vector<std::weak_ptr<athenasip::Channel>> _made;

  std::shared_ptr<athenasip::types::Realm> seed_realm(const std::string& name) {
    auto realm = std::make_shared<athenasip::types::Realm>(name);
    realm->id = 1;
    realm->nonce_secret = "secret";
    realm->registration_timeout = 3600;
    store->realm_create(realm);
    return realm;
  }

  // An empty ha1_sha256 is a subscriber that can only answer an MD5 challenge.
  std::shared_ptr<athenasip::types::Subscriber> seed_subscriber(std::uint64_t id, const std::string& uri, const std::string& ha1,
                                                                const std::string& ha1_sha256 = "") {
    auto subscriber = std::make_shared<athenasip::types::Subscriber>();
    subscriber->id = id;
    subscriber->identity = std::make_shared<athenasip::types::SIPIdentity>(uri);
    subscriber->ha1 = ha1;
    subscriber->ha1_sha256 = ha1_sha256;
    store->subscriber_create(subscriber);
    return subscriber;
  }

  // Raw SIP in, as the read loop hands it over.
  void receive(const std::shared_ptr<athenasip::Channel>& channel, const std::string& raw) {
    const auto split = raw.find("\r\n\r\n");

    auto message = std::make_shared<athenasip::SIPMessage>();
    message->header = std::make_shared<athenasip::SIPHeader>(split == std::string::npos ? raw : raw.substr(0, split));

    if (split != std::string::npos) {
      message->body = raw.substr(split + 4);
      message->body_length = static_cast<unsigned int>(message->body.size());
    }

    on_strand([&]() { channel->receive(message); });
    settle();
  }

  // The node is stopped and must then be freed; anything a derived fixture held is gone by now.
  ~CoreFixture() {
    if (!stop_node(core, timers, _made)) ADD_FAILURE() << "the Core outlived its fixture: something it holds holds it";
  }

  // A transaction user's work is a chain of strand hops, and handing a message in only starts it. Each round
  // drains the strand; a REGISTER is about six hops deep, and a round on an empty queue costs nothing.
  void settle(int rounds = 32) {
    for (int i = 0; i < rounds; ++i) core->call_on_strand([]() {});
  }

  // Raw SIP out, parsed back and split on Content-Length.
  static std::vector<std::shared_ptr<athenasip::SIPMessage>> written(const std::shared_ptr<MockConnection>& connection) {
    std::vector<std::shared_ptr<athenasip::SIPMessage>> messages;

    const auto& raw = connection->written;
    std::size_t pos = 0;

    while (pos < raw.size()) {
      const auto end = raw.find("\r\n\r\n", pos);
      if (end == std::string::npos) break;

      auto message = std::make_shared<athenasip::SIPMessage>();
      message->header = std::make_shared<athenasip::SIPHeader>(raw.substr(pos, end - pos));

      std::size_t body_length = 0;
      if (message->header->contains("Content-Length")) {
        auto length = message->header->headers_map["Content-Length"][0]->as<athenasip::headers::UIntHeader>();
        if (length != nullptr) body_length = static_cast<std::size_t>(length->value);
      }

      message->body = raw.substr(end + 4, body_length);
      messages.push_back(message);

      pos = end + 4 + body_length;
    }

    return messages;
  }

  // Every response with this code, in the order written.
  static std::vector<std::shared_ptr<athenasip::SIPMessage>> responses_with(const std::shared_ptr<MockConnection>& connection, int code) {
    std::vector<std::shared_ptr<athenasip::SIPMessage>> found;
    for (const auto& message : written(connection)) {
      if (message->header->type == athenasip::SIPHeader::Type::Response && message->header->response_code == code) found.push_back(message);
    }
    return found;
  }

  // The first response with this code, or nullptr.
  static std::shared_ptr<athenasip::SIPMessage> response_with(const std::shared_ptr<MockConnection>& connection, int code) {
    for (const auto& message : written(connection)) {
      if (message->header->type == athenasip::SIPHeader::Type::Response && message->header->response_code == code) return message;
    }
    return nullptr;
  }

  // The first request with this method, or nullptr.
  static std::shared_ptr<athenasip::SIPMessage> request_with(const std::shared_ptr<MockConnection>& connection, const std::string& method) {
    for (const auto& message : written(connection)) {
      if (message->header->type == athenasip::SIPHeader::Type::Request && message->header->request_method == method) return message;
    }
    return nullptr;
  }
};
