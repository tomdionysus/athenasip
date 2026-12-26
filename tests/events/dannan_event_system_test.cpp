//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include "events/dannan_event_system.h"

#include <gtest/gtest.h>

#include <boost/asio/io_context.hpp>
#include <memory>
#include <string>
#include <vector>

#include "helpers/fake_bus_helper.h"
#include "mocks/logger_mock.h"

using namespace athenasip;
using events::DannanEventSystem;
using events::Subscription;

namespace {

using Seen = std::vector<std::string>;

class DannanEventSystemTest : public testing::Test {
 protected:
  std::shared_ptr<DannanEventSystem> make(std::size_t index, const std::string& will = "") {
    auto system = std::make_shared<DannanEventSystem>(std::make_shared<MockLogger>(), _bus.node(index), _io.get_executor());
    const auto id = _bus.node(index)->node_id();
    if (!will.empty()) system->will_set("nodes/" + id + "/status", will);
    bool ok = false;
    system->connect(_io.get_executor(), [&ok](plugins::Status status) { ok = status.ok; });
    run();
    EXPECT_TRUE(ok);
    return system;
  }

  std::shared_ptr<Subscription> hear(const std::shared_ptr<DannanEventSystem>& system, const std::string& filter, Seen& seen) {
    std::shared_ptr<Subscription> made;
    system->subscribe(
        _io.get_executor(), filter, [&seen](std::string topic, std::string message) { seen.push_back(topic + "=" + message); },
        [&made](plugins::Result<std::shared_ptr<Subscription>> result) { made = result.value; });
    run();
    return made;
  }

  void run() {
    _io.restart();
    _io.poll();
  }

  boost::asio::io_context _io;
  FakeBus _bus{3};
};

}  // namespace

TEST_F(DannanEventSystemTest, AnEventReachesTheMatchingSubscribersOfEveryNodeOnce) {
  auto a = make(0);
  auto b = make(1);
  Seen here, there, other;
  hear(a, "calls/#", here);
  hear(b, "calls/+/state", there);
  hear(b, "calls/7/media", other);

  a->publish("calls/7/state", "ringing");
  run();

  EXPECT_EQ(here, Seen{"calls/7/state=ringing"});
  EXPECT_EQ(there, Seen{"calls/7/state=ringing"});
  EXPECT_TRUE(other.empty());
}

TEST_F(DannanEventSystemTest, EventsFromOneNodeArriveInOrder) {
  auto a = make(0);
  auto b = make(1);
  Seen seen;
  hear(b, "n/#", seen);
  for (int i = 0; i < 4; ++i) a->publish("n/x", std::to_string(i));
  run();
  EXPECT_EQ(seen, (Seen{"n/x=0", "n/x=1", "n/x=2", "n/x=3"}));
}

TEST_F(DannanEventSystemTest, OneWhoLeavesHearsNoMoreNotEvenWhatWasOnItsWay) {
  auto a = make(0);
  Seen seen;
  auto subscription = hear(a, "x", seen);
  a->publish("x", "1");
  a->unsubscribe(_io.get_executor(), subscription, nullptr);
  a->publish("x", "2");
  run();
  EXPECT_TRUE(seen.empty());
}

TEST_F(DannanEventSystemTest, WhatIsNoTopicOrNoFilterIsRefused) {
  auto a = make(0);
  bool published = true;
  a->publish(_io.get_executor(), "calls/+", "x", [&published](plugins::Status status) { published = status.ok; });
  Seen seen;
  EXPECT_EQ(hear(a, "calls/#/x", seen), nullptr);
  EXPECT_FALSE(published);
}

// An event is gone once sent; a state is there for whoever asks later, on any node.
TEST_F(DannanEventSystemTest, ALaterSubscriberIsGivenTheLastStateButNoPastEvent) {
  auto a = make(0);
  auto b = make(1);
  a->publish_state("nodes/node-a/status", "starting");
  a->publish_state("nodes/node-a/status", "up");
  a->publish("nodes/node-a/other", "past");
  run();

  Seen seen;
  hear(b, "nodes/#", seen);
  EXPECT_EQ(seen, Seen{"nodes/node-a/status=up"});
}

TEST_F(DannanEventSystemTest, ANodeThatJoinsIsGivenTheStates) {
  auto a = make(0);
  _bus.cut(2);
  a->publish_state("nodes/node-a/status", "up");
  auto c = make(2);
  Seen seen;
  hear(c, "nodes/#", seen);
  EXPECT_TRUE(seen.empty());

  _bus.rejoin(2);
  run();
  EXPECT_EQ(seen, Seen{"nodes/node-a/status=up"});
}

// As an MQTT will: said for a node that vanished, once to each subscriber, and replaced when it is back.
TEST_F(DannanEventSystemTest, AVanishedNodesWillIsSaidOnEveryNodeLeftAndUndoneWhenItReturns) {
  auto a = make(0, "down");
  auto b = make(1, "down");
  auto c = make(2, "down");
  a->publish_state("nodes/node-a/status", "up");
  Seen at_b, at_c;
  hear(b, "nodes/node-a/#", at_b);
  hear(c, "nodes/node-a/#", at_c);

  _bus.cut(0);
  run();
  EXPECT_EQ(at_b, (Seen{"nodes/node-a/status=up", "nodes/node-a/status=down"}));
  EXPECT_EQ(at_c, at_b);

  _bus.rejoin(0);
  run();
  EXPECT_EQ(at_b.back(), "nodes/node-a/status=up");

  _bus.cut(0);
  run();
  EXPECT_EQ(at_b.back(), "nodes/node-a/status=down") << "the will is held again after a return";
}

TEST_F(DannanEventSystemTest, ANodeThatClosesLeavesNoWillAndNothingOnTheBus) {
  auto a = make(0, "down");
  auto b = make(1);
  Seen seen;
  hear(b, "nodes/#", seen);
  hear(a, "nodes/#", seen);

  a->close();
  a->close();
  EXPECT_FALSE(a->is_connected());
  EXPECT_EQ(_bus.node(0)->subscribers(), 0u);

  _bus.cut(0);
  run();
  EXPECT_TRUE(seen.empty());
}

// A node waiting for its cluster still tells its own console what happens.
TEST_F(DannanEventSystemTest, ANodeWithNoClusterYetHearsItselfAndJoinsWhenItIsFounded) {
  FakeBus unfounded(2, false);
  auto a = std::make_shared<DannanEventSystem>(std::make_shared<MockLogger>(), unfounded.node(0), _io.get_executor());
  auto b = std::make_shared<DannanEventSystem>(std::make_shared<MockLogger>(), unfounded.node(1), _io.get_executor());
  a->connect(_io.get_executor(), [](plugins::Status status) { EXPECT_TRUE(status.ok); });
  b->connect(_io.get_executor(), nullptr);
  EXPECT_FALSE(a->is_connected());

  Seen here, there;
  hear(a, "s", here);
  hear(b, "s", there);
  a->publish_state("s", "1");
  run();
  EXPECT_EQ(here, Seen{"s=1"});
  EXPECT_TRUE(there.empty());

  unfounded.found();
  run();
  EXPECT_TRUE(a->is_connected());
  EXPECT_EQ(there, Seen{"s=1"});
}
