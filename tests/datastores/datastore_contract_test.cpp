//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <ctime>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "../helpers/creation_reasons_helper.h"
#include "../helpers/datastore_records_helper.h"
#include "../helpers/fake_cluster_helper.h"
#include "../helpers/sync_datastore_helper.h"
#include "../mocks/logger_mock.h"
#include "config.h"
#include "datastores/dagda_datastore.h"
#include "datastores/memory_datastore.h"
#include "types/url.h"

using namespace athenasip;
using Kind = types::PresenceRecord::Kind;

namespace {

struct Subject {
  std::string name;
  std::function<std::shared_ptr<datastores::Datastore>(FakeCluster&)> make;
};

const auto kAlice = "sip:alice@example.com";
const auto kBob = "sip:bob@example.com";

std::shared_ptr<types::SIPIdentity> who(const std::string& uri) { return std::make_shared<types::SIPIdentity>(uri); }

// What datastore.h says of every driver, whatever it is written over.
class DatastoreContractTest : public testing::TestWithParam<Subject> {
 protected:
  void SetUp() override {
    auto driver = GetParam().make(_cluster);
    Config config(std::make_shared<MockLogger>());
    config.sip_node_id = "node-a";
    ASSERT_TRUE(driver->configure(YAML::Node(), config));
    _store = std::make_unique<SyncDatastore>(std::move(driver));
    ASSERT_TRUE(_store->connect());
  }

  FakeCluster _cluster{1, [] { return FakeCluster::Clock::now(); }};
  std::unique_ptr<SyncDatastore> _store;
};

}  // namespace

INSTANTIATE_TEST_SUITE_P(Drivers, DatastoreContractTest,
                         testing::Values(Subject{"memory",
                                                 [](FakeCluster&) {
                                                   return std::make_shared<datastores::MemoryDatastore>(std::make_shared<MockLogger>(),
                                                                                                        std::make_shared<types::URL>("memory://"));
                                                 }},
                                         Subject{"dagda",
                                                 [](FakeCluster& cluster) {
                                                   return std::make_shared<datastores::DagdaDatastore>(
                                                       std::make_shared<MockLogger>(), cluster.node(0), [] { return std::time(nullptr); },
                                                       [made = 0]() mutable { return std::to_string(++made); });
                                                 }}),
                         [](const auto& subject) { return subject.param.name; });

TEST_P(DatastoreContractTest, ARealmIsCreatedOnceUpdatedAndListed) {
  auto realm = stored::realm("example.com");
  EXPECT_FALSE(_store->realm_update(realm));
  EXPECT_TRUE(_store->realm_create(realm));
  EXPECT_FALSE(_store->realm_create(stored::realm("example.com")));

  auto changed = stored::realm("example.com");
  changed->registration_timeout = 120;
  changed->behaviour.qualify_interval = 30;
  EXPECT_TRUE(_store->realm_update(changed));

  const auto read = _store->realm_get_by_name("example.com");
  ASSERT_TRUE(read);
  EXPECT_EQ(read->registration_timeout, 120u);
  EXPECT_EQ(read->behaviour.qualify_interval, 30u);
  EXPECT_EQ(read->nonce_secret, "secret");

  // A setting taken away goes back to the server's.
  EXPECT_TRUE(_store->realm_update(realm));
  EXPECT_FALSE(_store->realm_get_by_name("example.com")->behaviour.qualify_interval);

  EXPECT_TRUE(_store->realm_create(stored::realm("example.com.au")));
  EXPECT_EQ(_store->realm_list().size(), 2u);
  EXPECT_FALSE(_store->realm_get_by_name("example"));
}

TEST_P(DatastoreContractTest, OnlyATakenNameIsSaidToExist) { expect_only_a_taken_name_exists(*_store->driver(), "example.com"); }

TEST_P(DatastoreContractTest, ARealmGoesWithItsSubscribersAndTheirBindings) {
  _store->realm_create(stored::realm("example.com"));
  _store->realm_create(stored::realm("example.org"));
  const auto alice = stored::subscriber(1, kAlice);
  const auto other = stored::subscriber(2, "sip:alice@example.org");
  _store->subscriber_create(alice);
  _store->subscriber_create(other);
  _store->subscriber_register(alice, stored::binding("sip:alice@192.0.2.1"), 60);
  _store->subscriber_register(other, stored::binding("sip:alice@192.0.2.2"), 60);

  EXPECT_TRUE(_store->realm_delete("example.com"));
  EXPECT_FALSE(_store->realm_delete("example.com"));

  EXPECT_FALSE(_store->realm_get_by_name("example.com"));
  EXPECT_FALSE(_store->subscriber_get(who(kAlice)));
  EXPECT_TRUE(_store->location_list(1).empty());
  EXPECT_TRUE(_store->subscriber_get(who("sip:alice@example.org")));
  EXPECT_EQ(_store->location_list(2).size(), 1u);
}

TEST_P(DatastoreContractTest, ASubscriberIsCreatedOnceUpdatedAndDeleted) {
  const auto alice = stored::subscriber(1, kAlice);
  EXPECT_FALSE(_store->subscriber_update(alice));
  EXPECT_TRUE(_store->subscriber_create(alice));
  EXPECT_FALSE(_store->subscriber_create(stored::subscriber(1, kAlice)));

  auto changed = stored::subscriber(1, kAlice);
  changed->ha1_sha256 = "cafe";
  changed->attributes["forward"] = "1902";
  EXPECT_TRUE(_store->subscriber_update(changed));

  // RFC 3261 19.1.4: the host without regard to case, the user part with.
  const auto read = _store->subscriber_get(who("sip:alice@EXAMPLE.com"));
  ASSERT_TRUE(read);
  EXPECT_EQ(read->id, 1u);
  EXPECT_EQ(read->ha1, "deadbeef");
  EXPECT_EQ(read->ha1_sha256, "cafe");
  EXPECT_EQ(read->attributes, changed->attributes);
  EXPECT_FALSE(_store->subscriber_get(who("sip:Alice@example.com")));

  EXPECT_TRUE(_store->subscriber_delete(who(kAlice)));
  EXPECT_FALSE(_store->subscriber_delete(who(kAlice)));
  EXPECT_FALSE(_store->subscriber_get(who(kAlice)));
}

TEST_P(DatastoreContractTest, SubscribersAreListedByRealmWithTheirAddresses) {
  _store->subscriber_create(stored::subscriber(1, kAlice));
  _store->subscriber_create(stored::subscriber(2, "sip:a/b%2f@example.com"));
  _store->subscriber_create(stored::subscriber(3, "sip:alice@example.org"));

  EXPECT_EQ(_store->subscriber_list("").size(), 3u);
  const auto listed = _store->subscriber_list("example.com");
  std::vector<std::string> users;
  for (const auto& each : listed) users.push_back(each->identity->uri->user);
  std::sort(users.begin(), users.end());
  const auto odd = who("sip:a/b%2f@example.com");
  EXPECT_EQ(users, (std::vector<std::string>{odd->uri->user, "alice"}));

  // A '/' in a user part is the user's, not the store's.
  EXPECT_TRUE(_store->subscriber_get(odd));
  EXPECT_FALSE(_store->subscriber_get(who("sip:a@example.com")));
}

TEST_P(DatastoreContractTest, EveryBindingIsKeptUntilItIsTakenOut) {
  const auto alice = stored::subscriber(1, kAlice);
  _store->subscriber_create(alice);
  EXPECT_TRUE(_store->subscriber_register(alice, stored::binding("sip:alice@192.0.2.1:5060", "node-a", "flow-1"), 60));
  EXPECT_TRUE(_store->subscriber_register(alice, stored::binding("sip:alice@192.0.2.1:5060", "node-b", "flow-2"), 60));
  EXPECT_TRUE(_store->subscriber_register(alice, stored::binding("sip:alice@10.0.0.1:5062"), 60));

  auto bindings = _store->location_list(1);
  ASSERT_EQ(bindings.size(), 2u);
  std::sort(bindings.begin(), bindings.end(), [](const auto& a, const auto& b) { return a.contact->host > b.contact->host; });
  EXPECT_EQ(bindings[0].node_id, "node-b");
  EXPECT_EQ(bindings[0].flow_id, "flow-2");
  EXPECT_EQ(bindings[0].subscriber_id, 1u);
  EXPECT_FALSE(bindings[0].nat);
  EXPECT_TRUE(bindings[1].nat);
  EXPECT_EQ(bindings[0].expires_at - bindings[0].registered_at, 60);

  const auto contact = std::make_shared<types::SIPUri>("sip:alice@192.0.2.1:5060");
  EXPECT_TRUE(_store->subscriber_unregister(alice, contact));
  EXPECT_FALSE(_store->subscriber_unregister(alice, contact));
  EXPECT_EQ(_store->location_list(1).size(), 1u);
}

TEST_P(DatastoreContractTest, AClosedFlowTakesOutOnlyItsOwnBinding) {
  const auto alice = stored::subscriber(1, kAlice);
  const auto contact = std::make_shared<types::SIPUri>("sip:alice@192.0.2.1:5060");
  _store->subscriber_register(alice, stored::binding("sip:alice@192.0.2.1:5060", "node-a", "flow-2"), 60);

  EXPECT_FALSE(_store->subscriber_unregister_flow(alice, contact, "node-a", "flow-1"));
  EXPECT_FALSE(_store->subscriber_unregister_flow(alice, contact, "node-b", "flow-2"));
  EXPECT_EQ(_store->location_list(1).size(), 1u);
  EXPECT_TRUE(_store->subscriber_unregister_flow(alice, contact, "node-a", "flow-2"));
  EXPECT_TRUE(_store->location_list(1).empty());
}

TEST_P(DatastoreContractTest, AUserIsOneWhateverTheCaseAndGoesWithTheirSessions) {
  EXPECT_FALSE(_store->user_update(stored::user("Ada")));
  EXPECT_FALSE(_store->user_create(stored::user("")));
  EXPECT_TRUE(_store->user_create(stored::user("Ada")));
  EXPECT_FALSE(_store->user_create(stored::user("ada")));
  EXPECT_TRUE(_store->user_update(stored::user("Ada", "another")));
  EXPECT_EQ(_store->user_get("ADA")->password_hash, "another");
  EXPECT_EQ(_store->user_get("ADA")->username, "Ada");
  EXPECT_EQ(_store->user_list().size(), 1u);

  EXPECT_TRUE(_store->session_create(stored::session("one", "Ada")));
  EXPECT_TRUE(_store->user_delete("ada"));
  EXPECT_FALSE(_store->user_delete("ada"));
  EXPECT_FALSE(_store->user_get("ada"));
  EXPECT_FALSE(_store->session_get("one"));
}

TEST_P(DatastoreContractTest, ASessionIsFoundByItsHashUntilItIsRevoked) {
  EXPECT_FALSE(_store->session_create(stored::session("", "ada")));
  EXPECT_FALSE(_store->session_create(stored::session("one", "")));
  auto lapsed = stored::session("old", "ada");
  lapsed.expires_at = std::time(nullptr) - 1;
  EXPECT_FALSE(_store->session_create(lapsed));

  for (const auto* hash : {"one", "two", "three"}) EXPECT_TRUE(_store->session_create(stored::session(hash, "Ada")));
  EXPECT_TRUE(_store->session_create(stored::session("four", "grace")));
  EXPECT_EQ(_store->session_get("one")->username, "ada");

  auto seen = stored::session("one", "ada");
  seen.last_seen_at += 5;
  EXPECT_TRUE(_store->session_create(seen));
  EXPECT_EQ(_store->session_get("one")->last_seen_at, seen.last_seen_at);

  EXPECT_TRUE(_store->session_delete("one"));
  EXPECT_TRUE(_store->session_delete("one"));
  EXPECT_FALSE(_store->session_get("one"));
  EXPECT_TRUE(_store->session_get("two"));

  EXPECT_TRUE(_store->session_delete_for_user("ADA"));
  EXPECT_FALSE(_store->session_get("two"));
  EXPECT_FALSE(_store->session_get("three"));
  EXPECT_TRUE(_store->session_get("four"));
}

TEST_P(DatastoreContractTest, ATrunkGoesWithItsStatus) {
  EXPECT_FALSE(_store->trunk_update(stored::trunk("Carrier")));
  EXPECT_TRUE(_store->trunk_create(stored::trunk("Carrier")));
  EXPECT_FALSE(_store->trunk_create(stored::trunk("carrier")));
  auto changed = stored::trunk("Carrier");
  changed->proxy = "sip:proxy.example";
  EXPECT_TRUE(_store->trunk_update(changed));
  EXPECT_EQ(_store->trunk_get("CARRIER")->proxy, "sip:proxy.example");
  EXPECT_EQ(_store->trunk_list().size(), 1u);

  boost::json::object status;
  status["state"] = "registered";
  EXPECT_TRUE(_store->trunk_status_set("Carrier", status));
  EXPECT_EQ(_store->trunk_status_get("carrier"), status);

  EXPECT_TRUE(_store->trunk_delete("carrier"));
  EXPECT_FALSE(_store->trunk_delete("carrier"));
  EXPECT_FALSE(_store->trunk_get("carrier"));
  EXPECT_FALSE(_store->trunk_status_get("carrier"));
}

TEST_P(DatastoreContractTest, AReofferIsCountedPerSubscriberAndProfile) {
  using media::Profile;
  EXPECT_TRUE(_store->reoffer_record(kAlice, Profile::PlainRtp, std::nullopt));
  EXPECT_TRUE(_store->reoffer_record(kAlice, Profile::PlainRtp, Profile::WebRtc));
  EXPECT_TRUE(_store->reoffer_record(kBob, Profile::PlainRtp, std::nullopt));

  const auto listed = _store->reoffer_list();
  ASSERT_EQ(listed.size(), 2u);
  const auto alice = std::find_if(listed.begin(), listed.end(), [](const auto& each) { return each.subscriber == kAlice; });
  ASSERT_NE(alice, listed.end());
  EXPECT_EQ(alice->count, 2u);
  EXPECT_EQ(alice->took, Profile::WebRtc);
}

TEST_P(DatastoreContractTest, ALeaseHasOneHolder) {
  EXPECT_TRUE(_store->lease("trunk/1", "node-a", 90));
  EXPECT_TRUE(_store->lease("trunk/1", "node-a", 90));
  EXPECT_FALSE(_store->lease("trunk/1", "node-b", 90));
  EXPECT_TRUE(_store->lease("trunk/2", "node-b", 90));
}

TEST_P(DatastoreContractTest, ACounterAddsUp) {
  EXPECT_EQ(_store->counter_get("calls"), 0);
  EXPECT_EQ(_store->counter_add("calls", 2), 2);
  EXPECT_EQ(_store->counter_add("calls", 3, 60), 5);
  EXPECT_EQ(_store->counter_add("calls", -5), 0);
  EXPECT_EQ(_store->counter_get("calls"), 0);
  EXPECT_EQ(_store->counter_add("a/b", 1), 1);
  EXPECT_EQ(_store->counter_get("a"), 0);
}

TEST_P(DatastoreContractTest, ACallIsUpUntilItEndsAndIsThenHistory) {
  const auto call = stored::call("one", kAlice, kBob);
  EXPECT_FALSE(_store->call_update(call));
  EXPECT_TRUE(_store->call_create(call));
  EXPECT_TRUE(_store->call_create(stored::call("two", kBob, "sip:carol@example.com")));

  EXPECT_EQ(_store->call_list().size(), 2u);
  EXPECT_EQ(_store->call_list_for_subscriber(kAlice).size(), 1u);
  EXPECT_EQ(_store->call_list_for_subscriber(kBob).size(), 2u);
  EXPECT_TRUE(_store->call_list_for_subscriber("").empty());
  EXPECT_TRUE(_store->call_history(10).empty());

  auto ended = stored::call("one", kAlice, kBob);
  ended->state = Call::State::Closed;
  ended->ended_at = std::time(nullptr);
  EXPECT_TRUE(_store->call_update(ended));

  EXPECT_EQ(_store->call_list().size(), 1u);
  EXPECT_TRUE(_store->call_list_for_subscriber(kAlice).empty());
  ASSERT_EQ(_store->call_history(10).size(), 1u);
  EXPECT_EQ(_store->call_history(10)[0]->id, "one");
  ASSERT_TRUE(_store->call_get("one"));
  EXPECT_EQ(_store->call_get("one")->state, Call::State::Closed);
  EXPECT_FALSE(_store->call_get("three"));
}

TEST_P(DatastoreContractTest, TheHistoryGivesTheLatestToEndFirst) {
  const auto now = std::time(nullptr);
  for (int i = 0; i < 5; ++i) {
    auto call = stored::call("call-" + std::to_string(i), kAlice, kBob);
    call->state = Call::State::Closed;
    call->ended_at = now - 100 + (i * 37) % 50;
    ASSERT_TRUE(_store->call_create(call));
  }

  const auto history = _store->call_history(3);
  ASSERT_EQ(history.size(), 3u);
  EXPECT_EQ(history[0]->id, "call-1");
  EXPECT_EQ(history[1]->id, "call-4");
  EXPECT_EQ(history[2]->id, "call-2");
  EXPECT_TRUE(_store->call_history(0).empty());
}

TEST_P(DatastoreContractTest, ASubscriptionIsListedUnderItsPresentityAndItsHolder) {
  EXPECT_FALSE(_store->presence_put(stored::presence(Kind::Subscription, "", kAlice), 60));
  EXPECT_FALSE(_store->presence_put(stored::presence(Kind::Subscription, "s1", ""), 60));
  EXPECT_FALSE(_store->presence_put(stored::presence(Kind::Subscription, "s1", kAlice), 0));

  EXPECT_TRUE(_store->presence_put(stored::presence(Kind::Subscription, "s1", kAlice, "node-a"), 60));
  EXPECT_TRUE(_store->presence_put(stored::presence(Kind::Subscription, "s1", kAlice, "node-b"), 60));
  EXPECT_TRUE(_store->presence_put(stored::presence(Kind::Subscription, "s2", kBob, "node-b"), 60));
  EXPECT_TRUE(_store->presence_put(stored::presence(Kind::Publication, "p1", kAlice), 60));

  EXPECT_TRUE(_store->presence_list_node("node-a").empty());
  EXPECT_EQ(_store->presence_list_node("node-b").size(), 2u);
  EXPECT_TRUE(_store->presence_list_node("").empty());
  ASSERT_EQ(_store->presence_list(kAlice, Kind::Subscription).size(), 1u);
  EXPECT_EQ(_store->presence_list(kAlice, Kind::Publication)[0].body, "<presence/>");
  EXPECT_FALSE(_store->presence_get(Kind::Publication, "s1"));

  EXPECT_TRUE(_store->presence_delete(Kind::Subscription, "s1"));
  EXPECT_TRUE(_store->presence_delete(Kind::Subscription, "s1"));
  EXPECT_FALSE(_store->presence_get(Kind::Subscription, "s1"));
  EXPECT_TRUE(_store->presence_list(kAlice, Kind::Subscription).empty());
  EXPECT_EQ(_store->presence_list_node("node-b").size(), 1u);
}

TEST_P(DatastoreContractTest, AnEntityTagIsReplacedOnce) {
  _store->presence_put(stored::presence(Kind::Publication, "tag-1", kAlice), 60);

  EXPECT_TRUE(_store->presence_replace(Kind::Publication, "tag-1", stored::presence(Kind::Publication, "tag-2", kAlice), 60));
  EXPECT_FALSE(_store->presence_replace(Kind::Publication, "tag-1", stored::presence(Kind::Publication, "tag-3", kAlice), 60));
  EXPECT_FALSE(_store->presence_get(Kind::Publication, "tag-1"));
  EXPECT_FALSE(_store->presence_get(Kind::Publication, "tag-3"));
  ASSERT_EQ(_store->presence_list(kAlice, Kind::Publication).size(), 1u);
  EXPECT_EQ(_store->presence_list(kAlice, Kind::Publication)[0].id, "tag-2");

  EXPECT_FALSE(_store->presence_replace(Kind::Publication, "tag-2", stored::presence(Kind::Publication, "tag-2", kAlice), 60));
  EXPECT_NE(_store->last_error(), "");

  EXPECT_TRUE(_store->presence_replace(Kind::Publication, "tag-2", std::nullopt, 0));
  EXPECT_FALSE(_store->presence_replace(Kind::Publication, "tag-2", std::nullopt, 0));
  EXPECT_TRUE(_store->presence_list(kAlice, Kind::Publication).empty());
}
