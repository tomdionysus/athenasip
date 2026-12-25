//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A binding goes when the connection it was made on closes (RFC 5626 section 7: a proxy that knows a flow has gone
// invalidates the bindings that use it). UDP has no connection to close.
#include <gtest/gtest.h>

#include <chrono>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <utility>

#include "channel.h"
#include "core.h"
#include "datastores/memory_datastore.h"
#include "events/topics.h"
#include "helpers/bus_heard_helper.h"
#include "helpers/core_fixture_helper.h"

using namespace athenasip;

namespace {

constexpr std::chrono::seconds kSettle{5};

struct Fixture : CoreFixture {
  std::shared_ptr<types::Subscriber> alice = seed_subscriber(7, "sip:alice@example.com", "deadbeef");
  std::shared_ptr<types::SIPUri> contact = std::make_shared<types::SIPUri>("sip:alice@192.0.2.10:5060");

  void close(const std::shared_ptr<Channel>& channel) {
    on_strand([&]() { channel->close(); });
    EXPECT_TRUE(core->bindings_settle(kSettle));
    settle();
  }

  std::size_t held() { return store->location_list(alice->id).size(); }

  bool register_for_push(const std::shared_ptr<Channel>& channel) {
    return await_on_strand(
               [&](plugins::StatusHandler handler) { core->subscriber_register(alice, contact, channel, 3600, "", std::move(handler), "", 0, true); })
        .ok;
  }
};

// A store whose answers to subscriber_register and subscriber_unregister_flow wait until the test lets them go.
class HeldDatastore : public datastores::MemoryDatastore {
 public:
  using MemoryDatastore::MemoryDatastore;

  void subscriber_register(plugins::Executor on, std::shared_ptr<types::Subscriber> subscriber, types::Location binding, std::uint32_t expires_seconds,
                           plugins::StatusHandler handler) override {
    _run([=, this]() { MemoryDatastore::subscriber_register(on, subscriber, binding, expires_seconds, handler); });
  }

  void subscriber_unregister_flow(plugins::Executor on, std::shared_ptr<types::Subscriber> subscriber, std::shared_ptr<types::SIPUri> contact,
                                  std::string node_id, std::string flow_id, plugins::Handler<bool> handler) override {
    _run([=, this]() { MemoryDatastore::subscriber_unregister_flow(on, subscriber, contact, node_id, flow_id, handler); });
  }

  // Called on the strand, as the operations are.
  bool hold = false;
  std::size_t waiting() const { return _held.size(); }
  void let_first_go() {
    auto next = std::move(_held.front());
    _held.pop_front();
    next();
  }
  void let_last_go() {
    auto next = std::move(_held.back());
    _held.pop_back();
    next();
  }

 private:
  void _run(std::function<void()> work) {
    if (hold) {
      _held.push_back(std::move(work));
    } else {
      work();
    }
  }

  std::deque<std::function<void()>> _held;
};

struct HeldFixture : Fixture {
  std::shared_ptr<HeldDatastore> held_store = std::make_shared<HeldDatastore>(logger, std::make_shared<types::URL>("memory://"));

  HeldFixture() {
    EXPECT_TRUE(stop_node(core, timers, _made));
    datastore = held_store;
    store = std::make_shared<SyncDatastore>(datastore);
    store->connect();
    core = std::make_shared<Core>(logger, config, datastore, event_system);
    core->timer_source_set(timers);
    store->subscriber_create(alice);
  }
};

}  // namespace

TEST(BindingCloseTest, EveryStreamTransportTakesItsBindingWithIt) {
  for (const auto* transport : {"tcp", "tls", "ws", "wss"}) {
    Fixture f;
    auto channel = f.make_channel("192.0.2.10", nullptr, transport);
    ASSERT_TRUE(f.register_binding(f.alice, f.contact, channel, 3600));
    ASSERT_EQ(f.held(), 1u) << transport;

    f.close(channel);
    EXPECT_EQ(f.held(), 0u) << transport;
  }
}

TEST(BindingCloseTest, AnOutboundBindingGoesToo) {
  Fixture f;
  auto channel = f.make_channel("192.0.2.10", nullptr, "tls");
  ASSERT_TRUE(f.register_outbound(f.alice, f.contact, channel, "<urn:uuid:00000000-0000-1000-8000-AABBCCDDEEFF>", 1));

  f.close(channel);
  EXPECT_EQ(f.held(), 0u);
}

TEST(BindingCloseTest, AUdpFlowThatIsSweptKeepsItsBinding) {
  Fixture f;
  auto channel = f.make_channel("192.0.2.10", nullptr, "udp");
  ASSERT_TRUE(f.register_binding(f.alice, f.contact, channel, 3600));

  f.close(channel);
  EXPECT_EQ(f.held(), 1u);
}

// A sleeping phone closes its connection, and its binding is what wakes it (RFC 8599).
TEST(BindingCloseTest, ABindingForPushStays) {
  Fixture f;
  auto channel = f.make_channel("192.0.2.10", nullptr, "tls");
  ASSERT_TRUE(f.register_for_push(channel));

  f.close(channel);
  EXPECT_EQ(f.held(), 1u);
}

TEST(BindingCloseTest, ABindingThatBecameOneForPushStays) {
  Fixture f;
  auto channel = f.make_channel("192.0.2.10", nullptr, "tls");
  ASSERT_TRUE(f.register_binding(f.alice, f.contact, channel, 3600));
  ASSERT_TRUE(f.register_for_push(channel));

  f.close(channel);
  EXPECT_EQ(f.held(), 1u);
}

// RFC 3327: the connection is the edge proxy's, not the client's.
TEST(BindingCloseTest, ABindingWithAPathStays) {
  Fixture f;
  auto channel = f.make_channel("192.0.2.20", nullptr, "tcp");
  ASSERT_TRUE(f.register_binding(f.alice, f.contact, channel, 3600, "<sip:edge.example.com;lr>"));

  f.close(channel);
  EXPECT_EQ(f.held(), 1u);
}

TEST(BindingCloseTest, OnlyTheClosedConnectionsBindingsGo) {
  Fixture f;
  auto desk = f.make_channel("192.0.2.10", nullptr, "tcp", 40001);
  auto mobile = f.make_channel("192.0.2.11", nullptr, "tcp", 40002);
  auto second = std::make_shared<types::SIPUri>("sip:alice@192.0.2.11:5060");
  ASSERT_TRUE(f.register_binding(f.alice, f.contact, desk, 3600));
  ASSERT_TRUE(f.register_binding(f.alice, second, mobile, 3600));

  f.close(desk);
  const auto left = f.store->location_list(7);
  ASSERT_EQ(left.size(), 1u);
  EXPECT_EQ(left[0].contact->host, "192.0.2.11");
}

// The client is back over a new connection before the node sees the old one close.
TEST(BindingCloseTest, AClientThatHasComeBackKeepsItsBinding) {
  Fixture f;
  auto before = f.make_channel("192.0.2.10", nullptr, "tcp", 40001);
  auto after = f.make_channel("192.0.2.10", nullptr, "tcp", 40002);
  ASSERT_TRUE(f.register_binding(f.alice, f.contact, before, 3600));
  ASSERT_TRUE(f.register_binding(f.alice, f.contact, after, 3600));

  f.close(before);
  EXPECT_EQ(f.held(), 1u);

  f.close(after);
  EXPECT_EQ(f.held(), 0u);
}

// The same, from the same address and port, so both connections have one flow ID.
TEST(BindingCloseTest, AClientBackFromTheSamePortKeepsItsBinding) {
  Fixture f;
  auto before = f.make_channel("192.0.2.10", nullptr, "tcp", 40001);
  ASSERT_TRUE(f.register_binding(f.alice, f.contact, before, 3600));
  auto after = f.make_channel("192.0.2.10", nullptr, "tcp", 40001);
  ASSERT_TRUE(f.register_binding(f.alice, f.contact, after, 3600));

  f.close(before);
  EXPECT_EQ(f.held(), 1u);

  f.close(after);
  EXPECT_EQ(f.held(), 0u);
}

TEST(BindingCloseTest, AClientBackFromTheSamePortForPushKeepsItsBinding) {
  Fixture f;
  auto before = f.make_channel("192.0.2.10", nullptr, "tls", 40001);
  ASSERT_TRUE(f.register_binding(f.alice, f.contact, before, 3600));
  auto after = f.make_channel("192.0.2.10", nullptr, "tls", 40001);
  ASSERT_TRUE(f.register_for_push(after));

  f.close(before);
  EXPECT_EQ(f.held(), 1u);
}

TEST(BindingCloseTest, AClientThatHasMovedToAnotherNodeKeepsItsBinding) {
  Fixture f;
  auto channel = f.make_channel("192.0.2.10", nullptr, "tcp");
  ASSERT_TRUE(f.register_binding(f.alice, f.contact, channel, 3600));

  types::Location elsewhere;
  elsewhere.contact = f.contact;
  elsewhere.node_id = "node-b";
  elsewhere.flow_id = channel->flow_id();
  ASSERT_TRUE(f.store->subscriber_register(f.alice, elsewhere, 3600));

  f.close(channel);
  EXPECT_EQ(f.held(), 1u);
}

// Presence hears of it once, and hears nothing when there was no binding left to remove.
TEST(BindingCloseTest, PresenceIsToldOnlyWhenABindingWent) {
  Fixture f;
  auto heard = std::make_shared<BusHeard>();
  f.bus->subscribe(events::topics::presence_changed("sip:alice@example.com"), BusHeard::into(heard));

  auto channel = f.make_channel("192.0.2.10", nullptr, "tcp", 40001);
  ASSERT_TRUE(f.register_binding(f.alice, f.contact, channel, 3600));
  f.close(channel);

  auto again = f.make_channel("192.0.2.10", nullptr, "tcp", 40002);
  ASSERT_TRUE(f.register_binding(f.alice, f.contact, again, 3600));
  ASSERT_TRUE(f.unregister_binding(f.alice, f.contact, again));
  f.close(again);

  // The last event is a marker: the bus keeps order, so whatever came before it has been heard.
  f.bus->publish(events::topics::presence_changed("sip:alice@example.com"), "marker");
  const auto messages = heard->wait_for(5);
  ASSERT_EQ(messages.size(), 5u);
  EXPECT_EQ(messages[0], "{\"binding\":\"written\"}");
  EXPECT_EQ(messages[1], "{\"binding\":\"removed\"}");
  EXPECT_EQ(messages[2], "{\"binding\":\"written\"}");
  EXPECT_EQ(messages[3], "{\"binding\":\"removed\"}");
  EXPECT_EQ(messages[4], "marker");
}

// The REGISTER's write is still on its way to the store when the connection closes.
TEST(BindingCloseTest, AConnectionThatClosesDuringTheWriteLeavesNoBinding) {
  HeldFixture f;
  auto channel = f.make_channel("192.0.2.10", nullptr, "tcp");

  f.on_strand([&]() {
    f.held_store->hold = true;
    f.core->subscriber_register(f.alice, f.contact, channel, 3600, "", [](plugins::Status) {});
    channel->close();
    f.held_store->hold = false;

    // The removal reaches the store before the write does, and finds nothing.
    if (f.held_store->waiting() > 1) f.held_store->let_last_go();
    ASSERT_EQ(f.held_store->waiting(), 1u);
    f.held_store->let_first_go();
  });

  EXPECT_TRUE(f.core->bindings_settle(kSettle));
  EXPECT_EQ(f.held(), 0u);
}

// What main() does on SIGTERM: every connection closes, and the store must not close before the removals are done.
TEST(BindingCloseTest, AStoppingNodeWaitsForItsBindingsToGo) {
  HeldFixture f;
  auto channel = f.make_channel("192.0.2.10", nullptr, "tcp");
  ASSERT_TRUE(f.register_binding(f.alice, f.contact, channel, 3600));

  f.on_strand([&]() {
    f.held_store->hold = true;
    f.core->channel_close_all();
    ASSERT_EQ(f.held_store->waiting(), 1u);
  });
  EXPECT_FALSE(f.core->bindings_settle(std::chrono::milliseconds(20))) << "the store has not answered";

  f.on_strand([&]() {
    f.held_store->hold = false;
    if (f.held_store->waiting() > 0) f.held_store->let_first_go();
  });
  EXPECT_TRUE(f.core->bindings_settle(kSettle));
  EXPECT_EQ(f.held(), 0u);
}
