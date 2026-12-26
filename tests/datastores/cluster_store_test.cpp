//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include "datastores/cluster_store.h"

#include <gtest/gtest.h>

#include <boost/asio/io_context.hpp>
#include <chrono>
#include <optional>
#include <string>
#include <vector>

#include "helpers/fake_cluster_helper.h"

using namespace athenasip;
using datastores::ClusterStore;
using plugins::Reason;

namespace {

// What the cluster design (draft 4f) promises a host, held to by the cluster the other tests stand on.
struct ClusterFixture {
  FakeCluster::Clock::time_point now{std::chrono::hours(1)};
  FakeCluster cluster;
  boost::asio::io_context io;

  explicit ClusterFixture(std::size_t nodes = 3, bool founded = true) : cluster(nodes, [this]() { return now; }, founded) {}

  template <typename Answer, typename Start>
  Answer wait(Start start) {
    std::optional<Answer> answer;
    start([&answer](Answer given) { answer = std::move(given); });
    EXPECT_FALSE(answer) << "answered inside the call";
    io.restart();
    io.poll();
    EXPECT_TRUE(answer);
    return answer.value_or(Answer{});
  }

  plugins::Status put(std::size_t node, const std::string& key, std::optional<std::string> value, std::uint32_t seconds = 0) {
    return wait<plugins::Status>([&](auto handler) { cluster.node(node)->commit(io.get_executor(), {{"space", key, value, seconds}}, handler); });
  }
  std::optional<std::string> get(std::size_t node, const std::string& key) {
    return wait<plugins::Result<std::optional<std::string>>>([&](auto handler) { cluster.node(node)->read(io.get_executor(), "space", key, handler); }).value;
  }
  plugins::Result<bool> decide(std::size_t node, const std::string& key, std::optional<std::string> expected, std::optional<std::string> value) {
    return wait<plugins::Result<bool>>([&](auto handler) { cluster.node(node)->decide(io.get_executor(), {"space", key, value, 0}, expected, handler); });
  }
  plugins::Result<bool> lease(std::size_t node, const std::string& holder) {
    return wait<plugins::Result<bool>>([&](auto handler) { cluster.node(node)->lease(io.get_executor(), "job", holder, 90, handler); });
  }
  ClusterStore::Page walk(const std::string& prefix, const std::string& after, std::size_t limit) {
    return wait<plugins::Result<ClusterStore::Page>>([&](auto handler) { cluster.node(0)->walk(io.get_executor(), "space", prefix, after, limit, handler); })
        .value;
  }
};

}  // namespace

TEST(ClusterStoreTest, ANodeNotFoundedRefusesEverythingAndSaysWhenItIs) {
  ClusterFixture f(1, false);
  EXPECT_EQ(f.cluster.node(0)->state().reason, Reason::not_founded);
  EXPECT_EQ(f.put(0, "a", "1").reason, Reason::not_founded);
  EXPECT_EQ(f.decide(0, "a", std::nullopt, "1").reason, Reason::not_founded);
  EXPECT_EQ(f.lease(0, "node-a").reason, Reason::not_founded);

  int told = 0;
  f.cluster.node(0)->on_state(f.io.get_executor(), [&told](plugins::Status state) { told += state.ok ? 1 : 0; });
  f.cluster.found();
  f.io.restart();
  f.io.poll();
  EXPECT_EQ(told, 1);
  EXPECT_TRUE(f.put(0, "a", "1").ok);
}

TEST(ClusterStoreTest, MergedWritesGoOnOnBothSidesAndTheLaterWins) {
  ClusterFixture f;
  ASSERT_TRUE(f.put(0, "a", "first").ok);
  ASSERT_TRUE(f.put(0, "gone", "first").ok);
  f.cluster.cut({2});

  EXPECT_TRUE(f.put(2, "a", "alone").ok);
  EXPECT_TRUE(f.put(2, "only", "alone").ok);
  EXPECT_TRUE(f.put(0, "a", "together").ok);
  EXPECT_TRUE(f.put(0, "gone", std::nullopt).ok);
  EXPECT_EQ(f.get(2, "a"), "alone");
  EXPECT_EQ(f.get(1, "a"), "together");

  f.cluster.join();
  for (const std::size_t node : {0, 1, 2}) {
    EXPECT_EQ(f.get(node, "a"), "together");
    EXPECT_EQ(f.get(node, "only"), "alone");
    EXPECT_EQ(f.get(node, "gone"), std::nullopt) << "a deletion is not undone by a copy that missed it";
  }
}

TEST(ClusterStoreTest, AKeyRemovedForGoodIsNotWrittenAgain) {
  ClusterFixture f;
  const std::string space = "administrators";
  ASSERT_TRUE(ClusterStore::removal_is_final(space));
  const auto commit = [&f](std::size_t node, std::vector<ClusterStore::Write> writes) {
    return f.wait<plugins::Status>([&](auto handler) { f.cluster.node(node)->commit(f.io.get_executor(), writes, handler); });
  };
  const auto held = [&f, &space](std::size_t node) {
    return f.wait<plugins::Result<std::optional<std::string>>>([&](auto handler) { f.cluster.node(node)->read(f.io.get_executor(), space, "a", handler); })
        .value;
  };
  ASSERT_TRUE(commit(0, {{space, "a", "first", 0}}).ok);
  f.cluster.cut({2});
  ASSERT_TRUE(commit(0, {{space, "a", std::nullopt, 0}}).ok);

  EXPECT_FALSE(commit(1, {{"space", "beside", "1", 0}, {space, "a", "edited", 0}}).ok);
  EXPECT_EQ(f.get(1, "beside"), std::nullopt) << "refused whole, the other keys with it";
  EXPECT_TRUE(commit(1, {{space, "a", std::nullopt, 0}}).ok) << "removing it again is no write";

  EXPECT_TRUE(commit(2, {{space, "a", "edited", 0}}).ok) << "this node has not heard of the removal";
  EXPECT_EQ(held(2), "edited");
  f.cluster.join();
  EXPECT_EQ(held(2), std::nullopt);
}

TEST(ClusterStoreTest, OnlyAMajorityDecides) {
  ClusterFixture f;
  ASSERT_TRUE(f.put(0, "tag", "one").ok);
  f.cluster.cut({2});

  EXPECT_EQ(f.decide(2, "tag", "one", "two").reason, Reason::no_majority);
  EXPECT_TRUE(f.decide(0, "tag", "one", "two").value);

  const auto second = f.decide(1, "tag", "one", "three");
  EXPECT_TRUE(second.ok);
  EXPECT_FALSE(second.value);
  EXPECT_EQ(f.get(0, "tag"), "two");
}

TEST(ClusterStoreTest, HalfIsNoMajority) {
  ClusterFixture f(2);
  f.cluster.cut({1});
  EXPECT_EQ(f.decide(0, "tag", std::nullopt, "one").reason, Reason::no_majority);
  EXPECT_EQ(f.decide(1, "tag", std::nullopt, "one").reason, Reason::no_majority);
}

TEST(ClusterStoreTest, ALeaseHasOneHolderUntilItsTermEnds) {
  ClusterFixture f;
  EXPECT_TRUE(f.lease(2, "node-c").value);
  EXPECT_FALSE(f.lease(0, "node-a").value);

  f.cluster.cut({2});
  EXPECT_EQ(f.lease(2, "node-c").reason, Reason::no_majority);
  EXPECT_FALSE(f.lease(0, "node-a").value) << "its holder is out of reach and may still be at work";

  f.now += std::chrono::seconds(90);
  EXPECT_TRUE(f.lease(0, "node-a").value);
}

TEST(ClusterStoreTest, ALeaseNotGivenYetSaysForHowLong) {
  ClusterFixture f;
  f.cluster.lease_wait(std::chrono::seconds(60));
  f.now += std::chrono::seconds(20);

  const auto refused = f.lease(0, "node-a");
  EXPECT_EQ(refused.reason, Reason::lease_wait);
  EXPECT_EQ(refused.wait, std::chrono::seconds(40));

  f.now += std::chrono::seconds(40);
  EXPECT_TRUE(f.lease(0, "node-a").value);
}

TEST(ClusterStoreTest, AWalkIsInOrderInPiecesAndWithoutTheLapsed) {
  ClusterFixture f;
  for (const auto* key : {"a/3", "a/1", "b/1", "a/4"}) ASSERT_TRUE(f.put(0, key, "held").ok);
  ASSERT_TRUE(f.put(0, "a/2", "brief", 10).ok);
  f.now += std::chrono::seconds(10);

  const auto first = f.walk("a/", "", 2);
  ASSERT_EQ(first.entries.size(), 2u);
  EXPECT_EQ(first.entries[0].key, "a/1");
  EXPECT_EQ(first.entries[1].key, "a/3");
  ASSERT_TRUE(first.next);

  const auto rest = f.walk("a/", *first.next, 2);
  ASSERT_EQ(rest.entries.size(), 1u);
  EXPECT_EQ(rest.entries[0].key, "a/4");
  EXPECT_FALSE(rest.next);
}
