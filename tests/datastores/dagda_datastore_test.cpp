//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include "datastores/dagda_datastore.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "../helpers/datastore_records_helper.h"
#include "../helpers/fake_cluster_helper.h"
#include "../helpers/sync_datastore_helper.h"
#include "../mocks/logger_mock.h"
#include "config.h"
#include "global_io_context.h"

using namespace athenasip;
using Kind = types::PresenceRecord::Kind;
using plugins::Reason;

namespace {

const auto kAlice = "sip:alice@example.com";

// Three nodes of one cluster, their stores' clocks advanced together by hand.
class DagdaDatastoreTest : public testing::Test {
 protected:
  explicit DagdaDatastoreTest(bool founded = true) : _cluster(3, [this] { return FakeCluster::Clock::time_point(std::chrono::seconds(_passed)); }, founded) {
    for (std::size_t i = 0; i < 3; ++i) {
      auto driver = std::make_shared<datastores::DagdaDatastore>(
          std::make_shared<MockLogger>(), _cluster.node(i), [this] { return _start + _passed; },
          [i, made = 0]() mutable { return std::to_string(i) + "-" + std::to_string(++made); });
      Config config(std::make_shared<MockLogger>());
      config.sip_node_id = "node-" + std::to_string(i);
      driver->configure(YAML::Node(), config);
      _nodes.push_back(std::make_unique<SyncDatastore>(driver));
    }
  }

  SyncDatastore& node(std::size_t index) { return *_nodes.at(index); }

  // Node 0 alone, away from 1 and 2.
  void cut() { _cluster.cut({0}); }

  plugins::Result<bool> lease(std::size_t index, const std::string& holder) {
    std::promise<plugins::Result<bool>> answer;
    node(index).driver()->lease(detail::get_global_io_context().get_executor(), "trunk/1", holder, 90, [&](auto result) { answer.set_value(result); });
    return answer.get_future().get();
  }

  plugins::Result<bool> replace(std::size_t index, const std::string& old_id, const std::string& id) {
    std::promise<plugins::Result<bool>> answer;
    node(index).driver()->presence_replace(detail::get_global_io_context().get_executor(), Kind::Publication, old_id,
                                           stored::presence(Kind::Publication, id, kAlice), 60, [&](auto result) { answer.set_value(result); });
    return answer.get_future().get();
  }

  const std::time_t _start = std::time(nullptr);
  std::atomic<std::time_t> _passed{0};
  FakeCluster _cluster;
  std::vector<std::unique_ptr<SyncDatastore>> _nodes;
};

class UnfoundedDagdaDatastoreTest : public DagdaDatastoreTest {
 protected:
  UnfoundedDagdaDatastoreTest() : DagdaDatastoreTest(false) {}
};

}  // namespace

TEST_F(UnfoundedDagdaDatastoreTest, NothingIsServedUntilTheClusterIsFounded) {
  std::promise<plugins::Status> answer;
  node(0).driver()->connect(detail::get_global_io_context().get_executor(), [&](auto status) { answer.set_value(status); });
  const auto status = answer.get_future().get();
  EXPECT_FALSE(status.ok);
  EXPECT_EQ(status.reason, Reason::not_founded);
  EXPECT_FALSE(node(0).is_connected());
  EXPECT_FALSE(node(0).user_create(stored::user("ada")));

  _cluster.found();
  EXPECT_TRUE(node(0).is_connected()) << "a node already running serves once the cluster is founded";
  EXPECT_TRUE(node(0).driver()->state().ok);
  EXPECT_TRUE(node(0).user_create(stored::user("ada")));
  node(0).close();
  EXPECT_FALSE(node(0).is_connected());
}

TEST_F(DagdaDatastoreTest, ANodeCutOffStillRegistersPhones) {
  const auto alice = stored::subscriber(1, kAlice);
  ASSERT_TRUE(node(1).subscriber_create(alice));
  cut();

  EXPECT_TRUE(node(0).subscriber_register(alice, stored::binding("sip:alice@192.0.2.1"), 60));
  EXPECT_TRUE(node(1).subscriber_register(alice, stored::binding("sip:alice@192.0.2.2"), 60));
  EXPECT_EQ(node(0).location_list(1).size(), 1u);

  _cluster.join();
  EXPECT_EQ(node(0).location_list(1).size(), 2u);
  EXPECT_EQ(node(2).location_list(1).size(), 2u);
}

TEST_F(DagdaDatastoreTest, ABindingLapses) {
  ASSERT_TRUE(node(0).subscriber_register(stored::subscriber(1, kAlice), stored::binding("sip:alice@192.0.2.1"), 60));
  _passed = 59;
  EXPECT_EQ(node(1).location_list(1).size(), 1u);
  _passed = 60;
  EXPECT_TRUE(node(1).location_list(1).empty());
}

TEST_F(DagdaDatastoreTest, ARealmChangedOnBothSidesKeepsBothChanges) {
  ASSERT_TRUE(node(0).realm_create(stored::realm("example.com")));
  cut();

  auto here = stored::realm("example.com");
  here->registration_timeout = 120;
  auto there = stored::realm("example.com");
  there->registration_minimum = 30;
  ASSERT_TRUE(node(0).realm_update(here));
  ASSERT_TRUE(node(1).realm_update(there));
  _cluster.join();

  const auto realm = node(2).realm_get_by_name("example.com");
  ASSERT_TRUE(realm);
  EXPECT_EQ(realm->registration_timeout, 120u);
  EXPECT_EQ(realm->registration_minimum, 30u);
}

TEST_F(DagdaDatastoreTest, ARealmDeletedOnOneSideStaysDeleted) {
  ASSERT_TRUE(node(0).realm_create(stored::realm("example.com")));
  cut();
  ASSERT_TRUE(node(0).realm_delete("example.com"));
  auto changed = stored::realm("example.com");
  changed->behaviour.qualify_interval = 30;
  ASSERT_TRUE(node(1).realm_update(changed));
  _cluster.join();

  EXPECT_FALSE(node(1).realm_get_by_name("example.com"));
  EXPECT_TRUE(node(1).realm_list().empty());

  // Made again, it has nothing of the one before.
  ASSERT_TRUE(node(1).realm_create(stored::realm("example.com")));
  EXPECT_FALSE(node(1).realm_get_by_name("example.com")->behaviour.qualify_interval);
}

TEST_F(DagdaDatastoreTest, ASubscriberChangedAfterADeletionElsewhereIsWhole) {
  ASSERT_TRUE(node(0).subscriber_create(stored::subscriber(1, kAlice)));
  cut();
  ASSERT_TRUE(node(0).subscriber_delete(std::make_shared<types::SIPIdentity>(kAlice)));
  auto changed = stored::subscriber(1, kAlice);
  changed->ha1 = "cafe";
  ASSERT_TRUE(node(1).subscriber_update(changed));
  _cluster.join();

  const auto read = node(0).subscriber_get(std::make_shared<types::SIPIdentity>(kAlice));
  ASSERT_TRUE(read);
  EXPECT_EQ(read->ha1, "cafe");
}

TEST_F(DagdaDatastoreTest, TwoSubscribersMadeApartUnderOneNameAreBothKept) {
  cut();
  ASSERT_TRUE(node(0).subscriber_create(stored::subscriber(20, kAlice)));
  ASSERT_TRUE(node(1).subscriber_create(stored::subscriber(3, kAlice)));
  _cluster.join();

  for (std::size_t i = 0; i < 3; ++i) {
    EXPECT_EQ(node(i).subscriber_list("example.com").size(), 2u);
    EXPECT_EQ(node(i).subscriber_get(std::make_shared<types::SIPIdentity>(kAlice))->id, 3u);
  }
  EXPECT_TRUE(node(2).subscriber_delete(std::make_shared<types::SIPIdentity>(kAlice)));
  EXPECT_FALSE(node(0).subscriber_get(std::make_shared<types::SIPIdentity>(kAlice)));
}

// Removing an administrator is final, however late the edit made elsewhere; adding the name again makes another.
TEST_F(DagdaDatastoreTest, AnAdministratorRemovedOnOneSideStaysRemoved) {
  ASSERT_TRUE(node(0).user_create(stored::user("ada", "one")));
  cut();
  ASSERT_TRUE(node(0).user_delete("ada"));
  ASSERT_TRUE(node(1).user_update(stored::user("ada", "two")));
  _cluster.join();

  for (std::size_t i = 0; i < 3; ++i) {
    EXPECT_FALSE(node(i).user_get("ada"));
    EXPECT_TRUE(node(i).user_list().empty());
  }
  EXPECT_FALSE(node(1).user_update(stored::user("ada", "three")));
  EXPECT_TRUE(node(1).user_create(stored::user("ada", "four")));
  EXPECT_TRUE(node(0).user_get("ada"));
}

TEST_F(DagdaDatastoreTest, DeletingAnAdministratorLeavesNoSecondOneOfThatName) {
  cut();
  ASSERT_TRUE(node(0).user_create(stored::user("ada", "one")));
  ASSERT_TRUE(node(1).user_create(stored::user("Ada", "two")));
  _cluster.join();
  EXPECT_EQ(node(2).user_list().size(), 2u);
  EXPECT_EQ(node(2).user_get("ada")->password_hash, node(0).user_get("ada")->password_hash);

  EXPECT_TRUE(node(2).user_delete("ada"));
  EXPECT_FALSE(node(0).user_get("ada"));
}

TEST_F(DagdaDatastoreTest, ALeaseNeedsAMajority) {
  EXPECT_TRUE(lease(0, "node-0").value);
  cut();

  const auto alone = lease(0, "node-0");
  EXPECT_FALSE(alone.ok);
  EXPECT_EQ(alone.reason, Reason::no_majority);

  const auto taken = lease(1, "node-1");
  EXPECT_TRUE(taken.ok);
  EXPECT_FALSE(taken.value);
  _passed = 90;
  EXPECT_TRUE(lease(1, "node-1").value);
}

TEST_F(DagdaDatastoreTest, ALeaseNotGivenYetSaysForHowLong) {
  _cluster.lease_wait(std::chrono::seconds(40));
  const auto refused = lease(0, "node-0");
  EXPECT_EQ(refused.reason, Reason::lease_wait);
  EXPECT_EQ(refused.wait, std::chrono::seconds(40));
}

TEST_F(DagdaDatastoreTest, AnEntityTagIsNotReplacedWithoutAMajority) {
  ASSERT_TRUE(node(0).presence_put(stored::presence(Kind::Publication, "tag-1", kAlice), 60));
  cut();

  const auto alone = replace(0, "tag-1", "tag-2");
  EXPECT_FALSE(alone.ok);
  EXPECT_EQ(alone.reason, Reason::no_majority);
  EXPECT_TRUE(replace(1, "tag-1", "tag-3").value);

  // A publication made anew needs nobody.
  EXPECT_TRUE(node(0).presence_put(stored::presence(Kind::Publication, "tag-4", kAlice), 60));
  _cluster.join();
  EXPECT_FALSE(node(0).presence_get(Kind::Publication, "tag-1"));
  EXPECT_EQ(node(0).presence_list(kAlice, Kind::Publication).size(), 2u);
}

TEST_F(DagdaDatastoreTest, CountsMadeOnBothSidesAddUp) {
  ASSERT_EQ(node(0).counter_add("calls", 1), 1);
  ASSERT_EQ(node(1).counter_add("calls", 2), 3);
  cut();
  EXPECT_EQ(node(0).counter_add("calls", 4), 7);
  EXPECT_EQ(node(1).counter_add("calls", 8), 11);
  _cluster.join();
  EXPECT_EQ(node(2).counter_get("calls"), 15);
}

TEST_F(DagdaDatastoreTest, TheNodesCountWithinOneWindow) {
  ASSERT_EQ(node(0).counter_add("tries", 1, 60), 1);
  _passed = 50;
  ASSERT_EQ(node(1).counter_add("tries", 1, 60), 2);
  _passed = 60;
  EXPECT_EQ(node(2).counter_get("tries"), 0);
  EXPECT_EQ(node(1).counter_add("tries", 1, 60), 1);
}

// Each is a read and then a write: without turns, those that overlap are lost.
TEST_F(DagdaDatastoreTest, CountsMadeAtOnceOnOneNodeAreAllCounted) {
  constexpr int kAdds = 50;
  std::vector<std::promise<std::int64_t>> answers(kAdds);
  for (auto& answer : answers) {
    node(0).driver()->counter_add(detail::get_global_io_context().get_executor(), "calls", 1, 0,
                                  [&answer](plugins::Result<std::int64_t> result) { answer.set_value(result.value); });
  }
  for (auto& answer : answers) answer.get_future().get();
  EXPECT_EQ(node(1).counter_get("calls"), kAdds);
}

TEST_F(DagdaDatastoreTest, AReofferCountedOnTwoNodesIsOneRecord) {
  ASSERT_TRUE(node(0).reoffer_record(kAlice, media::Profile::PlainRtp, std::nullopt));
  _passed = 5;
  ASSERT_TRUE(node(1).reoffer_record(kAlice, media::Profile::PlainRtp, media::Profile::WebRtc));

  const auto listed = node(2).reoffer_list();
  ASSERT_EQ(listed.size(), 1u);
  EXPECT_EQ(listed[0].count, 2u);
  EXPECT_EQ(listed[0].last_at, _start + 5);
  EXPECT_EQ(listed[0].took, media::Profile::WebRtc);
}

TEST_F(DagdaDatastoreTest, AnEndedCallIsForgottenAfterTheRetention) {
  auto call = stored::call("one", kAlice, "sip:bob@example.com");
  ASSERT_TRUE(node(0).call_create(call));
  call->state = Call::State::Closed;
  call->ended_at = _start;
  ASSERT_TRUE(node(0).call_update(call));

  _passed = 30 * 24 * 60 * 60 - 1;
  EXPECT_TRUE(node(1).call_get("one"));
  _passed = 30 * 24 * 60 * 60 + 1;
  EXPECT_FALSE(node(1).call_get("one"));
  EXPECT_TRUE(node(1).call_history(10).empty());
}

// The sweep of a cut-off side closes the other's calls; whoever wrote last, the call is in one list only.
TEST_F(DagdaDatastoreTest, ACallEndedOnOneSideIsNotAlsoUp) {
  ASSERT_TRUE(node(0).call_create(stored::call("one", kAlice, "sip:bob@example.com")));
  cut();
  auto ended = stored::call("one", kAlice, "sip:bob@example.com");
  ended->state = Call::State::Closed;
  ended->ended_at = _start;
  ASSERT_TRUE(node(0).call_update(ended));
  ASSERT_TRUE(node(1).call_update(stored::call("one", kAlice, "sip:bob@example.com")));
  _cluster.join();

  EXPECT_EQ(node(2).call_history(10).size() + node(2).call_list().size(), 1u);
}
